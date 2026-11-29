"""Entry scripts of this folder import this; it runs tools/_paths.py, the one list of the module folders."""
import importlib.util
import os

_target = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', 'tools', '_paths.py')
if os.path.isfile(_target):   # a frozen EXE has no source folders
    _spec = importlib.util.spec_from_file_location('_edf6_paths', _target)
    _spec.loader.exec_module(importlib.util.module_from_spec(_spec))
