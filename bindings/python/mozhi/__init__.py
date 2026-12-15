"""mozhi — Python bindings for the Mozhi native runtime (engine ABI 1).

Pure ctypes over the tested C host API (bindings/include/mozhi.h). No
compiler dependency at import time: a Runtime loads verified MZX packages
produced by `mz build app.mz --format mzx --mode portable -o app.mzx`.

Library discovery order:
    1. MOZHI_ENGINE_LIB environment variable (path to libmozhi_engine.so)
    2. system library search path (LD_LIBRARY_PATH, ldconfig)
    3. sibling lib/ directory inside this package

Example:
    from mozhi import Runtime

    rt = Runtime.load_file("app.mzx")
    print(rt.run().output, end="")

The 3.12.0 native toolchain executes the package entrypoint and captures its
stdout; results are text bytes. Source compilation, module imports and
host-registered native functions are CLI/interpreter capabilities, not part
of this shared-library ABI.
"""
from __future__ import annotations

import ctypes
import os
from pathlib import Path
from typing import Optional, Union

ENGINE_LIB_NAME = "libmozhi_engine.so"
RUNTIME_ABI = 1
_MAX_INPUT = 1 << 30  # 1 GiB since 3.16.1 (was 16 MiB); mirrors mzx MAX_FILE


class MozhiError(Exception):
    """Raised when a package cannot be loaded or a run fails."""


def _find_engine() -> Optional[str]:
    env = os.environ.get("MOZHI_ENGINE_LIB")
    if env and Path(env).exists():
        return env
    sibling = Path(__file__).resolve().parent / "lib" / ENGINE_LIB_NAME
    if sibling.exists():
        return str(sibling)
    return None


class RunResult:
    """Program stdout captured by one execution."""

    def __init__(self, output: bytes):
        self.output_bytes = output

    @property
    def output(self) -> str:
        return self.output_bytes.decode("utf-8", errors="replace")

    def __str__(self) -> str:  # convenient print(result)
        return self.output


class Runtime:
    """A loaded MZX package ready for execution.

    Create with Runtime.load_file(path) or Runtime.load_bytes(data).
    Instances are context managers; each run() is a fresh, independent
    execution of the entrypoint.
    """

    def __init__(self, _handle: ctypes.c_void_p, _lib: ctypes.CDLL):
        self._handle = _handle
        self._lib = _lib

    # -- construction ----------------------------------------------------
    @classmethod
    def library_path(cls) -> Optional[str]:
        return _find_engine()

    @classmethod
    def _load(cls, data: bytes) -> "Runtime":
        lib = cls._open_library()
        raw = ctypes.create_string_buffer(bytes(data), len(data))
        err = ctypes.create_string_buffer(256)
        handle = lib.mz_runtime_new(raw, len(data), err, 256)
        if not handle:
            raise MozhiError(err.value.decode("utf-8", errors="replace") or "load failed")
        return cls(ctypes.c_void_p(handle), lib)

    @classmethod
    def load_bytes(cls, data: bytes) -> "Runtime":
        if len(data) > _MAX_INPUT:
            raise MozhiError("package exceeds the 16 MiB engine limit")
        return cls._load(data)

    @classmethod
    def load_file(cls, path: Union[str, os.PathLike]) -> "Runtime":
        data = Path(path).read_bytes()
        return cls.load_bytes(data)

    # -- execution --------------------------------------------------------
    def run(self) -> RunResult:
        """Execute the entrypoint once; capture all stdout as text bytes."""
        self._check_open()
        req = ctypes.c_size_t(0)
        err = ctypes.create_string_buffer(256)
        rc = self._lib.mz_runtime_run(
            self._handle, None, 0, ctypes.byref(req), err, 256
        )
        if rc == 2 and req.value:
            out = ctypes.create_string_buffer(req.value)
            rc = self._lib.mz_runtime_run(
                self._handle, out, req.value, None, err, 256
            )
            if rc == 0:
                return RunResult(out.raw[: req.value])
        if rc != 0:
            raise MozhiError(
                err.value.decode("utf-8", errors="replace") or f"run failed ({rc})"
            )
        return RunResult(b"")

    # -- lifecycle ---------------------------------------------------------
    @property
    def abi_version(self) -> int:
        return int(self._lib.mz_runtime_abi_version())

    def close(self) -> None:
        if getattr(self, "_handle", None):
            self._lib.mz_runtime_free(self._handle)
            self._handle = None

    def __enter__(self) -> "Runtime":
        return self

    def __exit__(self, *_exc) -> None:
        self.close()

    # -- internals ----------------------------------------------------------
    @staticmethod
    def _open_library() -> ctypes.CDLL:
        path = _find_engine()
        lib = ctypes.CDLL(path if path else ENGINE_LIB_NAME)
        lib.mz_runtime_abi_version.restype = ctypes.c_uint32
        lib.mz_runtime_abi_version.argtypes = []
        lib.mz_runtime_new.restype = ctypes.c_void_p
        lib.mz_runtime_new.argtypes = [
            ctypes.c_char_p,
            ctypes.c_size_t,
            ctypes.c_char_p,
            ctypes.c_size_t,
        ]
        lib.mz_runtime_run.restype = ctypes.c_int
        lib.mz_runtime_run.argtypes = [
            ctypes.c_void_p,
            ctypes.c_char_p,
            ctypes.c_size_t,
            ctypes.POINTER(ctypes.c_size_t),
            ctypes.c_char_p,
            ctypes.c_size_t,
        ]
        lib.mz_runtime_free.restype = None
        lib.mz_runtime_free.argtypes = [ctypes.c_void_p]
        if lib.mz_runtime_abi_version() != RUNTIME_ABI:
            raise MozhiError(
                f"engine ABI {lib.mz_runtime_abi_version()} != supported {RUNTIME_ABI}"
            )
        return lib

    def _check_open(self) -> None:
        if not getattr(self, "_handle", None):
            raise MozhiError("runtime is closed")

    def __del__(self):  # best-effort; close() is the deterministic path
        try:
            self.close()
        except Exception:
            pass


__all__ = ["Runtime", "RunResult", "MozhiError", "RUNTIME_ABI"]
__version__ = "3.12.0"
