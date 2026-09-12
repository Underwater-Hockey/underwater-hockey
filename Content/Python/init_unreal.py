# Auto-run by the Python plugin at editor startup (Content/Python is on sys.path).
# Registers the ClaudeDevTools MCP toolset so Claude can drive the running editor.
# Can also be run on demand from the console:  py "<project>/Content/Python/init_unreal.py"
import importlib
import os
import sys
import unreal

_HERE = os.path.dirname(os.path.abspath(__file__))
if _HERE not in sys.path:
    sys.path.insert(0, _HERE)

try:
    import claude_dev_tools
    importlib.reload(claude_dev_tools)
    claude_dev_tools.register()
except Exception as e:  # noqa
    unreal.log_error("ClaudeDevTools failed to load: %r" % e)
    raise
