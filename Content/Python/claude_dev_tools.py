"""ClaudeDevTools - project MCP toolset so Claude can change the running editor without a restart.

Registered from Content/Python/init_unreal.py (auto-run at editor start) and exposed through the
Unreal MCP plugin as toolset 'claude_dev_tools.ClaudeDevTools'. Bootstrap into a running editor:
    py "<project>/Content/Python/init_unreal.py"
"""
import contextlib
import io
import os
import sys
import traceback

import unreal
import toolset_registry

_LOG = os.path.normpath(os.path.join(unreal.Paths.project_log_dir(), unreal.Paths.get_project_file_path().rsplit("/", 1)[-1].replace(".uproject", ".log")))


def _capture(fn):
    buf = io.StringIO()
    with contextlib.redirect_stdout(buf), contextlib.redirect_stderr(buf):
        try:
            fn(buf)
        except Exception:  # noqa
            traceback.print_exc(file=buf)
    out = buf.getvalue()
    return out if out.strip() else "(ok, no output)"


@unreal.uclass()
class ClaudeDevTools(unreal.ToolsetDefinition):
    """Live-development tools for the Underwater Hockey project: run Python or console commands inside the
    running editor, trigger a Live Coding C++ compile, rebuild the level from Scripts/build_level.py,
    and read the tail of the editor log. Nothing here requires closing the editor."""

    @toolset_registry.tool_call
    @staticmethod
    def exec_python(code: str) -> str:
        """Executes Python source inside the editor's interpreter (the `unreal` module is available).
        Set a variable named `result` to have its repr appended to the output.

        Args:
            code: Python source code to execute.

        Returns:
            Captured stdout/stderr, plus 'RESULT: <repr>' if `result` was set, or a traceback on error.
        """
        def run(buf):
            g = {"unreal": unreal, "__name__": "__claude__"}
            exec(compile(code, "<claude>", "exec"), g)
            if "result" in g:
                print("RESULT:", repr(g["result"]))
        return _capture(run)

    @toolset_registry.tool_call
    @staticmethod
    def run_script(path: str) -> str:
        """Executes a Python file inside the editor, e.g. Scripts/build_level.py (path may be
        absolute or relative to the project directory).

        Args:
            path: Path of the .py file to run.

        Returns:
            Captured output or a traceback.
        """
        full = path if os.path.isabs(path) else os.path.join(unreal.Paths.project_dir(), path)
        full = os.path.normpath(full)
        def run(buf):
            src = open(full, "r", encoding="utf-8").read()
            g = {"unreal": unreal, "__name__": "__main__", "__file__": full}
            exec(compile(src, full, "exec"), g)
        return _capture(run)

    @toolset_registry.tool_call
    @staticmethod
    def console_command(command: str) -> str:
        """Runs an editor console command (e.g. 'stat fps', 'r.ScreenPercentage 100',
        'LiveCoding.Compile', 'ModelContextProtocol.RefreshTools').

        Args:
            command: The console command line.

        Returns:
            'ok' or a traceback.
        """
        def run(buf):
            world = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
            unreal.SystemLibrary.execute_console_command(world, command)
            print("ok:", command)
        return _capture(run)

    @toolset_registry.tool_call
    @staticmethod
    def live_coding_compile() -> str:
        """Triggers a Live Coding compile of the project's C++ (same as Ctrl+Alt+F11). The compile is
        asynchronous: poll log_tail for 'Live coding' lines to see success or errors. Function-body
        changes patch in place; changed default values in constructors/headers only apply to newly
        constructed objects (patch the CDO with exec_python for immediate effect), and adding
        UPROPERTYs or changing class layout needs a full rebuild.

        Returns:
            'ok' or a traceback.
        """
        def run(buf):
            world = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
            unreal.SystemLibrary.execute_console_command(world, "LiveCoding.Compile")
            print("Live Coding compile requested")
        return _capture(run)

    @toolset_registry.tool_call
    @staticmethod
    def rebuild_level() -> str:
        """Re-runs Scripts/build_level.py inside the editor (re-imports RawAssets, rebuilds materials,
        recreates and saves /Game/Pool/Maps/PoolLevel) and leaves the new level open. Stop PIE first.

        Returns:
            Captured output or a traceback.
        """
        def prep(buf):
            ues = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem)
            if ues.get_game_world() is not None:
                unreal.get_editor_subsystem(unreal.LevelEditorSubsystem).editor_request_end_play()
                print("PIE was running; requested stop. Call rebuild_level again in a moment.")
                return
            # PoolLevel cannot be deleted while it is the open map: switch to a blank untitled map first
            unreal.EditorLoadingAndSavingUtils.new_blank_map(False)
            print("switched to a blank map")
        pre = _capture(prep)
        if "requested stop" in pre:
            return pre
        out = pre + ClaudeDevTools.run_script("Scripts/build_level.py")
        def post(buf):
            # build_level saves the map but the editor is left on the scratch Untitled world; open the real one
            les = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
            print("reopened PoolLevel:", les.load_level("/Game/Pool/Maps/PoolLevel"))
        return out + _capture(post)

    @toolset_registry.tool_call
    @staticmethod
    def log_tail(lines: int = 60, contains: str = "") -> str:
        """Returns the last N lines of the editor log (Saved/Logs/PoolSnorkeler.log), optionally only
        lines containing a substring (case-insensitive).

        Args:
            lines: Number of matching lines to return from the end.
            contains: Optional substring filter.

        Returns:
            The log lines joined with newlines.
        """
        try:
            with open(_LOG, "r", encoding="utf-8", errors="replace") as f:
                data = f.readlines()
        except Exception as e:  # noqa
            return "could not read %s: %r" % (_LOG, e)
        if contains:
            c = contains.lower()
            data = [l for l in data if c in l.lower()]
        return "".join(data[-lines:])

    @toolset_registry.tool_call
    @staticmethod
    def rebuild_full(force_level: bool = False) -> str:
        """Full rebuild without the user: stops PIE, saves all dirty packages, launches (detached, in its
        own console window) rebuild_and_relaunch.bat - rebuild_and_relaunch.sh on Linux/macOS - which
        waits for this editor to exit, runs setup.bat /auto (setup.sh --auto) to compile and optionally
        rebuild the level, relaunches the editor, then quits this editor.
        Progress is written to Saved/setup_result.txt (RUNNING / OK / FAIL + error lines) and the compiler
        output to Saved/setup_build.log; the MCP connection returns when the new editor is up.

        Args:
            force_level: If true, passes /rebuild (--rebuild) so Content/Pool is wiped and PoolLevel
                rebuilt headlessly.

        Returns:
            Status text (the editor quits a moment after this returns).
        """
        def run(buf):
            import subprocess
            proj = os.path.normpath(unreal.Paths.convert_relative_path_to_full(unreal.Paths.project_dir()))
            if sys.platform.startswith("win"):
                script = os.path.join(proj, "rebuild_and_relaunch.bat")
                args = ["cmd.exe", "/c", script] + (["/rebuild"] if force_level else [])
                # CREATE_NEW_CONSOLE | CREATE_NEW_PROCESS_GROUP
                spawn_kw = dict(creationflags=0x00000010 | 0x00000200)
            else:
                script = os.path.join(proj, "rebuild_and_relaunch.sh")
                args = [script] + (["--rebuild"] if force_level else [])
                # No console to create; start_new_session detaches it from the dying editor instead.
                spawn_kw = dict(start_new_session=True)
            if not os.path.exists(script):
                raise RuntimeError("missing " + script)
            ues = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem)
            if ues.get_game_world() is not None:
                unreal.get_editor_subsystem(unreal.LevelEditorSubsystem).editor_request_end_play()
                print("PIE stop requested")
            saved = unreal.EditorLoadingAndSavingUtils.save_dirty_packages(True, True)
            print("save_dirty_packages:", saved)
            subprocess.Popen(args, cwd=proj, close_fds=True, stdin=subprocess.DEVNULL,
                             stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, **spawn_kw)
            print("launched", script)
            unreal.SystemLibrary.quit_editor()
            print("quit_editor requested; watch Saved/setup_result.txt")
        return _capture(run)

    @toolset_registry.tool_call
    @staticmethod
    def reload_toolset() -> str:
        """Re-imports this module (after editing claude_dev_tools.py) and re-registers the toolset,
        then asks the MCP plugin to refresh its tool list.

        Returns:
            Status text.
        """
        def run(buf):
            import importlib, sys
            mod = sys.modules[__name__]
            try:
                mod._registration.unregister()
            except Exception as e:  # noqa
                print("unregister:", e)
            importlib.reload(mod)
            mod.register()
            print("reloaded")
        return _capture(run)


from toolset_registry.registration import Registration  # noqa: E402
_registration = Registration([ClaudeDevTools])


def register():
    ok = _registration.register()
    try:
        world = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
        unreal.SystemLibrary.execute_console_command(world, "ModelContextProtocol.RefreshTools")
    except Exception as e:  # noqa
        unreal.log_warning("ClaudeDevTools: RefreshTools failed: %r" % e)
    unreal.log("ClaudeDevTools registered: %s" % ok)
    return ok
