"""Transparent local TCP relay for the installed P300/SSVEP speller protocol.

Default: forward original bytes both ways and record only online result fields.
No training/user-info payload is saved. Task forwarding requires explicit mapping.
"""
import argparse
import asyncio
import json
from pathlib import Path
import re
import struct
import time

from send_command import send

MAX_FRAME = 1024 * 1024


class FrameDecoder:
    def __init__(self):
        self.buffer = bytearray()

    def feed(self, chunk):
        self.buffer.extend(chunk)
        frames = []
        while len(self.buffer) >= 4:
            length = struct.unpack_from('!I', self.buffer)[0]
            if not 0 < length <= MAX_FRAME:
                raise ValueError('Unsupported frame size; observation disabled for this connection')
            if len(self.buffer) < 4 + length:
                break
            payload = bytes(self.buffer[4:4+length])
            del self.buffer[:4+length]
            # Ignore non-JSON frames without affecting transparent transport.
            try:
                frames.append(json.loads(payload.decode('utf-8')))
            except (ValueError, UnicodeError):
                continue
        return frames


def extract_result(msg):
    if not isinstance(msg, dict) or msg.get('msg') != 'ipc_algorithm_test':
        return None
    args = msg.get('result_args')
    if not isinstance(args, dict):
        return None
    data = args.get('data')
    if type(data) is int:
        index = data
    elif isinstance(data, str) and re.fullmatch(r'\d{1,4}', data):
        index = int(data)
    else:
        return None
    algorithm = msg.get('algorithm_name')
    if not isinstance(algorithm, str) or not 1 <= len(algorithm) <= 256 or not 0 <= index <= 4095:
        return None
    return {'timestamp': time.time(), 'algorithm_name': algorithm, 'result_index': index}


async def pipe(reader, writer, observer=None):
    decoder = FrameDecoder() if observer else None
    while True:
        chunk = await reader.read(65536)
        if not chunk:
            return
        writer.write(chunk)
        await writer.drain()
        if decoder:
            try:
                for msg in decoder.feed(chunk):
                    event = extract_result(msg)
                    if event:
                        observer(event)
            except ValueError as exc:
                print(str(exc), flush=True)
                decoder = None


async def proxy_connection(reader, writer, upstream_host, upstream_port, observer):
    upstream_writer = None
    tasks = []
    try:
        upstream_reader, upstream_writer = await asyncio.wait_for(
            asyncio.open_connection(upstream_host, upstream_port), timeout=3)
        tasks = [asyncio.create_task(pipe(reader, upstream_writer)),
                 asyncio.create_task(pipe(upstream_reader, writer, observer))]
        done, _ = await asyncio.wait(tasks, return_when=asyncio.FIRST_COMPLETED)
        for task in done:
            task.result()
    except (OSError, asyncio.TimeoutError) as exc:
        print(f'Connection ended: {exc}', flush=True)
    finally:
        for task in tasks:
            task.cancel()
        if tasks:
            await asyncio.gather(*tasks, return_exceptions=True)
        writer.close()
        if upstream_writer:
            upstream_writer.close()


async def main_async(args):
    mapping = json.loads(Path(args.mapping).read_text(encoding='utf-8')) if args.mapping else {}
    if args.forward_tasks and not mapping:
        raise ValueError('--forward-tasks requires a verified nonempty --mapping')
    output = Path(args.output)
    output.parent.mkdir(parents=True, exist_ok=True)
    queue = asyncio.Queue(maxsize=32)

    def observe(event):
        # A stale backlog must never later turn into robot tasks.
        try:
            queue.put_nowait(event)
        except asyncio.QueueFull:
            print('Result queue full; dropped event, no task sent', flush=True)

    async def consume():
        previous = None
        with output.open('a', encoding='utf-8') as log:
            while True:
                event = await queue.get()
                log.write(json.dumps(event, ensure_ascii=False) + '\n')
                log.flush()
                print(json.dumps(event, ensure_ascii=False), flush=True)
                key = (event['algorithm_name'], event['result_index'])
                duplicate = key == previous
                previous = key
                if not args.forward_tasks or duplicate or time.time() - event['timestamp'] > 2:
                    continue
                profile = mapping.get(event['algorithm_name'], {})
                command = profile.get('results', {}).get(str(event['result_index']))
                paradigm = profile.get('paradigm')
                if command not in ('search', 'grasp', 'stop') or paradigm not in ('P300', 'SSVEP'):
                    print('Unmapped result: no task sent', flush=True)
                    continue
                try:
                    result = await asyncio.to_thread(send, args.gateway_host, args.gateway_port, command, paradigm)
                    print(json.dumps({'gateway_response': result}, ensure_ascii=False), flush=True)
                except (OSError, ValueError, KeyError) as exc:
                    print(f'Task not acknowledged; no retry: {exc}', flush=True)

    worker = asyncio.create_task(consume())
    server = await asyncio.start_server(
        lambda r, w: proxy_connection(r, w, args.upstream_host, args.upstream_port, observe),
        args.listen_host, args.listen_port)
    print(f'Terminal -> {args.listen_host}:{args.listen_port} -> platform {args.upstream_host}:{args.upstream_port}', flush=True)
    print(f'Task forwarding: {args.forward_tasks}; results: {output}', flush=True)
    try:
        async with server:
            await server.serve_forever()
    finally:
        worker.cancel()
        await asyncio.gather(worker, return_exceptions=True)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--listen-host', default='127.0.0.1')
    parser.add_argument('--listen-port', type=int, default=8001)
    parser.add_argument('--upstream-host', default='127.0.0.1')
    parser.add_argument('--upstream-port', type=int, default=8000)
    parser.add_argument('--output', default='captures/online-results.jsonl')
    parser.add_argument('--forward-tasks', action='store_true')
    parser.add_argument('--mapping')
    parser.add_argument('--gateway-host', default='127.0.0.1')
    parser.add_argument('--gateway-port', type=int, default=8765)
    options = parser.parse_args()
    if (options.listen_host, options.listen_port) == (options.upstream_host, options.upstream_port):
        parser.error('Listen and upstream endpoints must differ')
    try:
        asyncio.run(main_async(options))
    except KeyboardInterrupt:
        pass
