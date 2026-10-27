"""Capture vendor bytes only. Never interpret bytes or send robot commands.

Use only after endpoint and TCP server/client role are known. A connection to a
vendor service can displace its normal client; this tool does not proxy traffic.
"""
import argparse
import json
from pathlib import Path
import socket
import time


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('mode', choices=['listen', 'connect'])
    p.add_argument('--host', default='127.0.0.1')
    p.add_argument('--port', type=int, required=True)
    p.add_argument('--seconds', type=float, default=60)
    p.add_argument('--output', default='captures/vendor-bytes.jsonl')
    args = p.parse_args()
    out = Path(args.output)
    out.parent.mkdir(parents=True, exist_ok=True)
    with socket.socket() as sock:
        sock.settimeout(args.seconds)
        if args.mode == 'listen':
            sock.bind((args.host, args.port))
            sock.listen(1)
            print(f'Waiting on {args.host}:{args.port}', flush=True)
            connection, _ = sock.accept()
        else:
            sock.connect((args.host, args.port))
            connection = sock
        end = time.monotonic() + args.seconds
        with connection, out.open('a', encoding='utf-8') as log:
            while time.monotonic() < end:
                connection.settimeout(max(0.01, end - time.monotonic()))
                try:
                    data = connection.recv(65536)
                except socket.timeout:
                    break
                if not data:
                    break
                # recv chunks are not vendor message boundaries.
                record = dict(timestamp=time.time(), hex=data.hex(),
                              text_preview=data.decode('utf-8', errors='replace'))
                log.write(json.dumps(record, ensure_ascii=False) + '\n')
                log.flush()
                print(f'Captured {len(data)} bytes', flush=True)


if __name__ == '__main__':
    main()
