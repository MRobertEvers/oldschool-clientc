"""Host-specific command lines used by the otherwise portable launcher."""

import os
import shutil
import sys


IS_WINDOWS = os.name == "nt"
PLATFORM_NAMES = ("windows", "macos", "linux")


def platform_name():
    """Stable profile-overlay name for the current host OS."""
    if IS_WINDOWS:
        return "windows"
    if sys.platform == "darwin":
        return "macos"
    return "linux"


def make_command(repo_root, target, make_args=(), parallel=False, directory="src"):
    """Return (argv, display) for one makefile target on this host.

    `directory` is the makefile's. On Windows it is always src: make.ps1 knows
    no other, and v4 is not built there."""
    make_args = list(make_args)
    if parallel and not any(arg == "-j" or arg.startswith("-j")
                            for arg in make_args):
        make_args.insert(0, "-j")
    if IS_WINDOWS:
        script = os.path.join(repo_root, "make.ps1")
        argv = [
            "powershell.exe", "-NoProfile", "-ExecutionPolicy", "Bypass",
            "-File", script,
        ] + make_args + [target]
        display = ".\\make.ps1 %s" % " ".join(make_args + [target])
        return argv, display

    argv = ["make", "-C", directory] + make_args + [target]
    return argv, " ".join(argv)


def _windows_sh():
    """Git for Windows' sh.exe, found the way make.ps1's environment finds it."""
    found = shutil.which("sh")
    if found:
        return found
    candidates = [
        r"C:\Program Files\Git\usr\bin",
        r"C:\Program Files (x86)\Git\usr\bin",
        os.path.join(os.environ.get("LOCALAPPDATA", ""), "Programs", "Git",
                     "usr", "bin"),
    ]
    # git.exe on PATH is <Git>\cmd\git.exe: its sh.exe is <Git>\usr\bin.
    git = shutil.which("git")
    if git:
        candidates.insert(0, os.path.join(
            os.path.dirname(os.path.dirname(git)), "usr", "bin"))
    for directory in candidates:
        path = os.path.join(directory, "sh.exe")
        if os.path.isfile(path):
            return path
    return None


def shell_script_command(repo_root, script, args=()):
    """Return (argv, env_updates) running a repository .sh script on this host.

    Through sh rather than the script's own executable bit (a checkout with
    core.fileMode off records it 100644). On Windows there is no /bin/sh, and
    the scripts' `make -C src ...` needs what .\\make.ps1 puts on PATH: the
    repository's MinGW toolchain (gcc, mingw32-make) and Git's sh.exe, with
    CC=gcc because make's own default `cc` does not exist there.
    """
    if not IS_WINDOWS:
        return ["/bin/sh", script] + list(args), {}
    sh = _windows_sh()
    if not sh:
        raise RuntimeError(
            "no sh.exe found: %s is a POSIX script; install Git for Windows "
            "or put its usr\\bin on PATH" % script)
    toolchain_bin = os.path.join(repo_root, "toolchains", "mingw64", "bin")
    if not os.path.isfile(os.path.join(toolchain_bin, "gcc.exe")):
        raise RuntimeError(
            "%s is not extracted yet; run `.\\make.ps1 win64` once, which "
            "unpacks it from lib\\mingw64-win64-toolchain.zip" % toolchain_bin)
    path = os.pathsep.join(
        [toolchain_bin, os.path.dirname(sh), os.environ.get("PATH", "")])
    env = {"PATH": path}
    if not os.environ.get("CC"):
        env["CC"] = "gcc"
    # A script reads its arguments as POSIX paths.
    args = [arg.replace("\\", "/") for arg in args]
    return [sh, script] + args, env


def python_command(argv):
    """Run repository helpers with the interpreter already running launch."""
    return [sys.executable] + list(argv)
