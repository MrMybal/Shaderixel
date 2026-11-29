"""Notices required by Shaderixel's selected, source-built CyUI modules."""
from pathlib import Path
import shutil

NOTICES = (
    'LICENSE', 'THIRD_PARTY_NOTICES.md', 'third_party/jetbrains-mono/OFL.txt',
    'third_party/texteditor/LICENSE', 'third_party/lexilla/License.txt',
    'third_party/scintilla/License.txt', 'third_party/SciTE-Properties-License.txt',
    'third_party/code-syntax.lock.json',
)


def copy_cyui_notices(destination):
    source = Path(__file__).resolve().parents[1] / 'external/cyui'
    for relative in NOTICES:
        target = Path(destination) / 'licences/cyui' / relative
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(source / relative, target)
