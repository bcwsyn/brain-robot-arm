"""Send a normalized command. This is NOT a HybridBCI vendor-protocol decoder."""
import argparse
import json
import os
import socket
import time
import uuid


def send(host, port, command, paradigm='manual'):
    message = dict(token=os.environ['BCI_BRIDGE_TOKEN'], id=str(uuid.uuid4()),
                   timestamp=time.time(), command=command, paradigm=paradigm)
    with socket.create_connection((host, port), timeout=3) as connection:
        connection.settimeout(12)
        connection.sendall((json.dumps(message) + '\n').encode())
        with connection.makefile('rb') as stream:
            return json.loads(stream.readline(16384))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('command', choices=['status', 'search', 'grasp', 'stop'])
    parser.add_argument('--host', default='127.0.0.1')
    parser.add_argument('--port', type=int, default=8765)
    parser.add_argument('--paradigm', choices=['manual', 'P300', 'SSVEP'], default='manual')
    args = parser.parse_args()
    print(json.dumps(send(args.host, args.port, args.command, args.paradigm), ensure_ascii=False, indent=2))
