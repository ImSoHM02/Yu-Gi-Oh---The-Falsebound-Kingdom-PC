"""The test runners' programs die with the runner (tools/checks/vs_online_test.py, tools/checks/vs_replay_test.py).

On Windows every started program goes into one job object with JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE: the job's only handle is this
process's, so when the runner ends in any way (a hard Python crash, a killed console, a full disk) Windows closes it and ends every
program in the job. Elsewhere the programs are killed at the runner's exit (atexit: not after a hard crash). Only programs this runner
started are ever touched.
"""
from __future__ import annotations

import atexit
import subprocess
import sys

_job = None
_started: list[subprocess.Popen] = []


def _windows_job():
    global _job
    if _job is not None:
        return _job
    import ctypes
    from ctypes import wintypes

    k32 = ctypes.WinDLL("kernel32", use_last_error=True)

    class BASIC(ctypes.Structure):
        _fields_ = [("PerProcessUserTimeLimit", ctypes.c_int64), ("PerJobUserTimeLimit", ctypes.c_int64),
                    ("LimitFlags", wintypes.DWORD), ("MinimumWorkingSetSize", ctypes.c_size_t),
                    ("MaximumWorkingSetSize", ctypes.c_size_t), ("ActiveProcessLimit", wintypes.DWORD),
                    ("Affinity", ctypes.c_size_t), ("PriorityClass", wintypes.DWORD), ("SchedulingClass", wintypes.DWORD)]

    class IO(ctypes.Structure):
        _fields_ = [(n, ctypes.c_uint64) for n in ("r", "w", "o", "rb", "wb", "ob")]

    class EXTENDED(ctypes.Structure):
        _fields_ = [("Basic", BASIC), ("Io", IO), ("ProcessMemoryLimit", ctypes.c_size_t), ("JobMemoryLimit", ctypes.c_size_t),
                    ("PeakProcessMemoryUsed", ctypes.c_size_t), ("PeakJobMemoryUsed", ctypes.c_size_t)]

    k32.CreateJobObjectW.restype = wintypes.HANDLE
    k32.CreateJobObjectW.argtypes = [ctypes.c_void_p, wintypes.LPCWSTR]
    k32.SetInformationJobObject.argtypes = [wintypes.HANDLE, ctypes.c_int, ctypes.c_void_p, wintypes.DWORD]
    k32.AssignProcessToJobObject.argtypes = [wintypes.HANDLE, wintypes.HANDLE]
    job = k32.CreateJobObjectW(None, None)
    if not job:
        raise OSError(ctypes.get_last_error(), "CreateJobObject failed")
    info = EXTENDED()
    info.Basic.LimitFlags = 0x2000  # JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE
    if not k32.SetInformationJobObject(job, 9, ctypes.byref(info), ctypes.sizeof(info)):  # JobObjectExtendedLimitInformation
        raise OSError(ctypes.get_last_error(), "SetInformationJobObject failed")
    _job = (k32, job)
    return _job


def _kill_started():
    for p in _started:
        if p.poll() is None:
            p.kill()


def guard(p: subprocess.Popen) -> subprocess.Popen:
    """Ties a started program to this runner's life. Returns it."""
    if sys.platform == "win32":
        try:
            k32, job = _windows_job()
            if not k32.AssignProcessToJobObject(job, int(p._handle)):  # type: ignore[attr-defined]
                print(f"  (job object: process {p.pid} not assigned; it is killed at exit instead)")
                _started.append(p)
        except OSError as e:
            print(f"  (job object unavailable: {e}; programs are killed at exit instead)")
            _started.append(p)
    else:
        _started.append(p)
    return p


atexit.register(_kill_started)
