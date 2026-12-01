#!/usr/bin/env python3
"""Stream a trusted CI command and expose failure tails as GitHub annotations.
Retain the original exit status; never turn a failed test into an artifact-only
success. This helper is not shipped in native runtime/npm packages.
"""
import argparse
from collections import deque
from pathlib import Path
import subprocess
import sys


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--log', type=Path, required=True)
    parser.add_argument('command', nargs=argparse.REMAINDER)
    args = parser.parse_args()
    if not args.command:
        parser.error('a command is required')
    args.log.parent.mkdir(parents=True, exist_ok=True)
    tail = deque(maxlen=60)
    with args.log.open('w') as log:
        with subprocess.Popen(args.command, stdout=subprocess.PIPE,
                              stderr=subprocess.STDOUT, text=True,
                              errors='replace') as process:
            for line in process.stdout:
                print(line, end='', flush=True)
                log.write(line)
                tail.append(line)
            status = process.wait()
    if status:
        message = ''.join(tail)[-12000:]
        message = message.replace('%', '%25').replace('\r', '%0D').replace('\n', '%0A')
        print(f'::error title=Native 3.11 validation failed::{message}', flush=True)
    return status if status >= 0 else 128 - status


if __name__ == '__main__':
    sys.exit(main())
