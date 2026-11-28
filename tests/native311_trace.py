#!/usr/bin/env python3
"""Linux ptrace proof of actual native source/MZX/standalone exec paths.
Exit 77 means tracing denied/unavailable, not a passing execution-path proof.
"""
import argparse
import ctypes
import json
import os
from pathlib import Path
import platform
import signal
import struct
import subprocess
import tempfile

libc = ctypes.CDLL(None, use_errno=True)
libc.ptrace.restype = ctypes.c_long


def ptrace(request, pid, addr=0, data=0):
    rc = libc.ptrace(request, pid, ctypes.c_void_p(addr), ctypes.c_void_p(data))
    if rc == -1:
        n = ctypes.get_errno()
        raise OSError(n, os.strerror(n))
    return rc


def trace(command, expect_jit=False):
    pid = os.fork()
    if pid == 0:
        if libc.ptrace(0, 0, None, None) == -1:
            os._exit(77)
        fd = os.open('/dev/null', os.O_WRONLY)
        os.dup2(fd, 1)
        os.dup2(fd, 2)
        os.close(fd)
        os.kill(os.getpid(), signal.SIGSTOP)
        os.execve(str(command[0]), list(map(str, command)), {'PATH': ''})
    _, status = os.waitpid(pid, 0)
    if not os.WIFSTOPPED(status):
        raise PermissionError('ptrace unavailable')
    try:
        ptrace(0x4200, pid, 0, 1 | 2 | 4 | 8 | 16 | (1 << 20))
    except OSError:
        os.kill(pid, signal.SIGKILL)
        os.waitpid(pid, 0)
        raise
    live, execs, children, exits = {pid}, [], [], []
    pending, memory_events, writable_anonymous, finalized = {}, [], set(), []
    # PTRACE_GET_SYSCALL_INFO is architecture-independent on Linux >=5.3.
    calls = ({9: 'mmap', 10: 'mprotect', 329: 'pkey_mprotect'}
             if platform.machine() == 'x86_64' else
             {222: 'mmap', 226: 'mprotect', 288: 'pkey_mprotect'})
    ptrace(24, pid)
    while live:
        p, status = os.waitpid(-1, 0x40000000)
        if os.WIFEXITED(status) or os.WIFSIGNALED(status):
            rc = os.WEXITSTATUS(status) if os.WIFEXITED(status) else -os.WTERMSIG(status)
            exits.append(rc)
            live.discard(p)
            continue
        event, sig = status >> 16, os.WSTOPSIG(status)
        if sig == (signal.SIGTRAP | 0x80):
            info = ctypes.create_string_buffer(128)
            ptrace(0x420e, p, ctypes.sizeof(info), ctypes.addressof(info))
            raw = info.raw
            if raw[0] == 1:  # syscall entry, nr then six u64 arguments
                nr, *args = struct.unpack_from('<7Q', raw, 24)
                if nr in calls:
                    kind, prot = calls[nr], args[2]
                    if prot & 6 == 6:
                        raise RuntimeError(f'W+X mapping attempted: {calls[nr]} {args}')
                    pending[p] = (kind, args)
            elif raw[0] == 2 and p in pending:
                kind, args = pending.pop(p)
                result, is_error = struct.unpack_from('<qB', raw, 24)
                if not is_error:
                    address = result if kind == 'mmap' else args[0]
                    memory_events.append({'operation': kind, 'address': address,
                                          'length': args[1], 'protection': args[2]})
                    if kind == 'mmap' and args[2] == 3 and args[3] & 0x20:
                        writable_anonymous.add(address)
                    if kind != 'mmap' and args[2] == 5 and address in writable_anonymous:
                        finalized.append(address)
            ptrace(24, p)
            continue
        if event in (1, 2, 3):
            child = ctypes.c_ulong()
            ptrace(0x4201, p, 0, ctypes.addressof(child))
            live.add(child.value)
            children.append(child.value)
        if event == 4:
            execs.append(os.readlink(f'/proc/{p}/exe'))
        ptrace(24, p, 0, 0 if sig in (signal.SIGSTOP, signal.SIGTRAP) else sig)
    if execs != [str(Path(command[0]).resolve())] or children or exits != [0]:
        raise RuntimeError(f'unexpected trace: {execs} children={children} exits={exits}')
    if expect_jit and not finalized:
        raise RuntimeError('no anonymous RW -> RX JIT finalization observed')
    return {'command': list(map(str, command)), 'execs': execs,
            'child_count': len(children), 'exit_codes': exits,
            'writable_executable_attempts': 0,
            'anonymous_rw_to_rx_count': len(finalized), 'memory_events': memory_events}


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--binary', type=Path, required=True)
    ap.add_argument('--output', type=Path)
    a = ap.parse_args()
    if platform.system() != 'Linux' or platform.machine() not in ('x86_64', 'aarch64'):
        ap.exit(77, 'ptrace proof requires Linux x64/ARM64\n')
    binary = a.binary.resolve()
    with tempfile.TemporaryDirectory(prefix='mozhi-trace-') as tmp:
        p = Path(tmp)
        source, mzx, standalone = p / 'main.mz', p / 'main.mzx', p / 'standalone'
        source.write_text('fn twice(n){return n*2} echo(twice(21))')
        for extra in [[], ['--standalone']]:
            subprocess.run([str(binary), 'build', str(source), '-o', str(standalone if extra else mzx), *extra], check=True, capture_output=True)
        commands = [[binary, '--version'], [binary, '--help'], [binary, 'run', source],
                    [binary, 'run', mzx], [standalone]]
        try:
            report = [trace(command, expect_jit=i >= 2) for i, command in enumerate(commands)]
        except PermissionError as e:
            ap.exit(77, f'tracing unavailable: {e}\n')
        text = json.dumps(report, indent=2) + '\n'
        if a.output:
            a.output.write_text(text)
        print(text)


if __name__ == '__main__':
    main()
