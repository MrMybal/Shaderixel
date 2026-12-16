"""Map four local SAM 3 or user masks to Shaderixel region IDs, for review."""
import argparse
import json
from pathlib import Path

import numpy as np
from PIL import Image


def sam3(weights, prompt):
    if not weights.is_dir():
        raise ValueError("Provide a local model directory")
    import torch
    from transformers import Sam3Model, Sam3Processor
    device = "cuda" if torch.cuda.is_available() else "cpu"
    processor = Sam3Processor.from_pretrained(weights, local_files_only=True)
    model = Sam3Model.from_pretrained(weights, local_files_only=True).to(device).eval()

    @torch.inference_mode()
    def mask(image, index):
        batch = processor(images=image, text=prompt, return_tensors="pt").to(device)
        output = model(**batch)
        item = processor.post_process_instance_segmentation(
            output, threshold=0.5, mask_threshold=0.5,
            target_sizes=batch["original_sizes"].tolist())[0]
        if len(item["masks"]) == 0:
            return np.zeros((image.height, image.width), dtype=bool)
        return item["masks"].bool().any(dim=0).cpu().numpy()
    return mask


def assign(folder, role, mask, threshold=0.65):
    meta = json.loads((folder/"regions.json").read_text("utf-8"))
    count = meta["total"]
    if not (0 < count <= 0xffffff and 0.5 <= threshold <= 1):
        raise ValueError("Invalid count or threshold")
    if role == "unknown" or role not in meta["roles"]:
        raise ValueError("Unknown Shaderixel role")
    # Use visible pixels only. Never assign a role to an occluded component.
    seen, hits = {}, {}
    for i in range(4):
        with Image.open(folder/f"ids-{i}.png") as ids, Image.open(folder/f"view-{i}.png") as view:
            if ids.size != view.size or ids.size != (640, 640):
                raise ValueError("Expected paired Shaderixel views at 640x640")
            rgb = np.asarray(ids.convert("RGB"), dtype=np.uint32)
            labels = rgb[..., 0]*65536 + rgb[..., 1]*256 + rgb[..., 2]
            selected = np.asarray(mask(view.convert("RGB"), i), dtype=bool)
            if selected.shape != labels.shape or labels.max() > count:
                raise ValueError("Mismatched mask or invalid region IDs")
            for table, pixels in ((seen, labels), (hits, labels[selected])):
                numbers, weights = np.unique(pixels, return_counts=True)
                for key, n in zip(numbers.tolist(), weights.tolist()):
                    if key:
                        table[key] = table.get(key, 0) + n
    proposals = []
    for key, total in sorted(seen.items()):
        confidence = hits.get(key, 0) / total
        if total >= 64 and confidence >= threshold:
            proposals.append(dict(id=key, role=role, confidence=round(confidence, 5)))
    if len(proposals) > 4096:
        raise ValueError("Too many assignments. Refine the prompt or the mesh partition.")
    return dict(mode="semantic", planes=meta["planes"], fingerprint=meta["fingerprint"],
                assignments=proposals, dryRun=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("folder", type=Path, help="Output of paint3d.semantic_views")
    parser.add_argument("role", help="Shaderixel role, for example handle")
    source = parser.add_mutually_exclusive_group(required=True)
    source.add_argument("--weights", type=Path, help="Local SAM 3 Transformers weights")
    source.add_argument("--masks", type=Path, help="Folder of mask-0.png ... mask-3.png")
    parser.add_argument("--prompt", help="SAM 3 concept, defaults to role")
    parser.add_argument("--threshold", type=float, default=0.65)
    parser.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()
    if args.out.exists():
        parser.error("Choose a new output file")

    def supplied(image, i):
        with Image.open(args.masks / f"mask-{i}.png") as source:
            return np.asarray(source.convert("L")) >= 128

    mask = supplied if args.masks else sam3(args.weights, args.prompt or args.role)
    result = assign(args.folder, args.role, mask, args.threshold)
    with args.out.open("x", encoding="utf-8") as f:
        json.dump(result, f, indent=2)
    print(f"{len(result['assignments'])} proposals to review")


if __name__ == "__main__":
    main()
