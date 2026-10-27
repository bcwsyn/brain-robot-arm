"""Run real local TCP server and client, save the observed responses, then stop."""
import json
import os
from pathlib import Path
import socket
import subprocess
import sys
import time

from send_command import send


def main():
    os.environ['BCI_BRIDGE_TOKEN'] = 'local-smoke-test-token-123456'
    with socket.socket() as reservation:
        reservation.bind(('127.0.0.1', 0))
        port = reservation.getsockname()[1]
    process = subprocess.Popen([sys.executable, str(Path(__file__).with_name('gateway.py')),
                                '--port', str(port)], stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    try:
        ready = False
        for _ in range(50):
            try:
                result = send('127.0.0.1', port, 'status')
                ready = True
                break
            except OSError:
                if process.poll() is not None:
                    raise RuntimeError(process.stderr.read().decode(errors='replace'))
                time.sleep(0.1)
        if not ready:
            raise RuntimeError('Server did not start')
        report = {'transport': 'local Windows TCP, real sockets', 'status': result}
        for command in ['search', 'stop']:
            report[command] = send('127.0.0.1', port, command, 'SSVEP')
            assert report[command]['success'] and report[command]['mode'] == 'dry_run'
        target = Path(__file__).resolve().parents[1] / 'verification.json'
        target.write_text(json.dumps(report, indent=2, ensure_ascii=False), encoding='utf-8')
        print(json.dumps(report, indent=2, ensure_ascii=False))
    finally:
        process.terminate()
        process.communicate(timeout=5)


if __name__ == '__main__':
    main()
