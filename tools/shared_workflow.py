# SPDX-License-Identifier: MIT
"""Load preparation tools independently of the qualified runtime submodule."""
import importlib.util
from pathlib import Path
import sys

_path = Path(__file__).resolve().parents[1] / 'gcnllr-tools/tools/workflow_support.py'
if not _path.is_file():
    raise RuntimeError('Initialize the gcnllr-tools submodule with git submodule update --init gcnllr-tools')
_spec = importlib.util.spec_from_file_location('_gcnllr_workflow_support', _path)
workflow = importlib.util.module_from_spec(_spec)
sys.path.insert(0, str(_path.parent))
try:
    _spec.loader.exec_module(workflow)
finally:
    sys.path.pop(0)
