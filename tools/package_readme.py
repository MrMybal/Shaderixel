"""Copy the bilingual product READMEs and their local illustrations into a package."""
from pathlib import Path
import re
import shutil

ROOT = Path(__file__).resolve().parents[1]
README_FILES = ('README.md', 'README.fr.md', 'VERSION.md', 'VERSION.fr.md')
README_IMAGES = ('assets/logo.png', 'website/media/ui-toolkit.webp') + tuple(
    f'website/media/{name}-{language}.webp'
    for name in ('layers', 'effect-lab', 'material')
    for language in ('en', 'fr')
)


def copy_readme(destination, *, unreal_dir='Unreal/Sources/ShaderixelLink'):
    destination = Path(destination)
    # Both guides live at the package root, beside the installed SDK.
    guide = (ROOT / 'docs/ASSISTANT_MCP.fr.md').read_text(encoding='utf-8')
    guide = guide.replace('](../sdk/', '](SDK/').replace('](../unreal/ShaderixelLink/', f']({unreal_dir}/')
    guide = guide.replace('](../examples/mcp-settings.json)', '](SDK/examples/mcp-settings.json)')
    (destination / 'Assistant-MCP.fr.md').write_text(guide, encoding='utf-8', newline='\n')
    shutil.copy2(ROOT / 'docs/AI_GUIDE.md', destination / 'Assistant-MCP.md')
    (destination / 'SDK/examples').mkdir(parents=True, exist_ok=True)
    shutil.copy2(ROOT / 'examples/mcp-settings.json', destination / 'SDK/examples/mcp-settings.json')
    for language in ("en", "fr"):
        source = ROOT / "docs" / ("CYINSTALLER.md" if language == "en" else "CYINSTALLER.fr.md")
        text = source.read_text(encoding='utf-8')
        for original, packaged in (('CYINSTALLER.md', 'CyInstaller.md'),
                                   ('CYINSTALLER.fr.md', 'CyInstaller.fr.md'),
                                   ('LINUX.md', 'docs/LINUX.md'),
                                   ('LINUX.fr.md', 'docs/LINUX.fr.md')):
            text = text.replace(']('+original+')', ']('+packaged+')')
        (destination / ("CyInstaller.md" if language == "en" else "CyInstaller.fr.md")).write_text(text, encoding='utf-8')
    (destination / 'docs').mkdir(exist_ok=True)
    for name in ('LINUX.md', 'LINUX.fr.md'):
        text = (ROOT / 'docs' / name).read_text(encoding='utf-8')
        text = text.replace('](CYINSTALLER.md)', '](../CyInstaller.md)')
        text = text.replace('](CYINSTALLER.fr.md)', '](../CyInstaller.fr.md)')
        (destination / 'docs' / name).write_text(text, encoding='utf-8')
    for relative in README_FILES + README_IMAGES:
        source = ROOT / relative
        target = destination / relative
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(source, target)
        if relative.endswith('.md'):
            # In a package the repository's examples/ documents live in Exemples/2D.
            text = target.read_text(encoding='utf-8')
            text = text.replace('](examples/', '](Exemples/2D/').replace('](sdk/', '](SDK/')
            text = text.replace('](docs/AI_GUIDE.md)', '](Assistant-MCP.md)')
            text = text.replace('](docs/ASSISTANT_MCP.fr.md)', '](Assistant-MCP.fr.md)')
            text = text.replace('](docs/CYINSTALLER.fr.md)', '](CyInstaller.fr.md)')
            text = text.replace('](docs/CYINSTALLER.md)', '](CyInstaller.md)')
            text = text.replace('](docs/CYINSTALLER.fr.md#', '](CyInstaller.fr.md#')
            text = text.replace('](docs/CYINSTALLER.md#', '](CyInstaller.md#')
            # Repository-only build/design references stay usable from both OS packages.
            source_url = 'https://github.com/MrMybal/Shaderixel/blob/v' + (ROOT / 'VERSION').read_text(encoding='ascii').strip() + '/'
            def repository_link(match):
                relative = match.group(1)
                if relative.startswith('docs/LINUX'):
                    return match.group(0)
                return '](' + source_url + relative + ')'
            text = re.sub(r'\]\(((?:docs/|cmake/|unreal/)[^)]+)\)', repository_link, text)
            target.write_text(text, encoding='utf-8', newline='\n')
