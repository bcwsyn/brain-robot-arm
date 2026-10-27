import asyncio
import json
import os
from pathlib import Path
import socket
import socketserver
import struct
import tempfile
import threading
from types import SimpleNamespace
import unittest
from unittest.mock import patch

from gateway import DryRun, Gateway, Handler
from hybridbci_proxy import FrameDecoder, MAX_FRAME, extract_result, proxy_connection, main_async


def frame(msg):
    body = json.dumps(msg, ensure_ascii=False).encode()
    return struct.pack('!I', len(body)) + body


class ProtocolTests(unittest.TestCase):
    def test_split_header_body_and_coalesced_frames(self):
        first, second = {'msg': 'one'}, {'msg': 'two'}
        wire = frame(first) + frame(second)
        parser = FrameDecoder()
        self.assertEqual(parser.feed(wire[:2]), [])
        self.assertEqual(parser.feed(wire[2:7]), [])
        self.assertEqual(parser.feed(wire[7:]), [first, second])

    def test_reject_unbounded_frame(self):
        with self.assertRaises(ValueError):
            FrameDecoder().feed(struct.pack('!I', MAX_FRAME + 1))

    def test_only_online_results_and_valid_indices(self):
        base = dict(msg='ipc_algorithm_test', algorithm_name='captured-name', result_args={'data': '3'})
        self.assertEqual(extract_result(base)['result_index'], 3)
        self.assertIsNone(extract_result({**base, 'msg': 'ipc_user_info'}))
        for value in [True, 1.8, '3.4', -1, None, {}, 'NaN']:
            with self.subTest(value=value):
                self.assertIsNone(extract_result({**base, 'result_args': {'data': value}}))


class RelayTests(unittest.IsolatedAsyncioTestCase):
    async def test_simulated_vendor_result_reaches_real_task_gateway(self):
        calls = []
        received = threading.Event()

        class Recorder(DryRun):
            def run(self, command):
                calls.append(command)
                received.set()
                return super().run(command)

        token = 'integration-test-token-12345'
        gateway = socketserver.TCPServer(('127.0.0.1', 0), Handler)
        gateway.gateway = Gateway(token, Recorder())
        thread = threading.Thread(target=gateway.serve_forever, daemon=True)
        thread.start()

        async def platform(reader, writer):
            await reader.readexactly(1)
            writer.write(frame(dict(msg='ipc_algorithm_test', algorithm_name='observed-test-name',
                                    result_args={'data': 2})))
            await writer.drain()
            await reader.read()
            writer.close()

        upstream = await asyncio.start_server(platform, '127.0.0.1', 0)
        with socket.socket() as reservation:
            reservation.bind(('127.0.0.1', 0))
            port = reservation.getsockname()[1]
        with tempfile.TemporaryDirectory() as temp, patch.dict(os.environ, BCI_BRIDGE_TOKEN=token):
            mapping = Path(temp) / 'mapping.json'
            mapping.write_text(json.dumps({'observed-test-name': {'paradigm': 'SSVEP', 'results': {'2': 'search'}}}))
            args = SimpleNamespace(mapping=str(mapping), forward_tasks=True, output=str(Path(temp)/'results.jsonl'),
                                   listen_host='127.0.0.1', listen_port=port, upstream_host='127.0.0.1',
                                   upstream_port=upstream.sockets[0].getsockname()[1],
                                   gateway_host='127.0.0.1', gateway_port=gateway.server_address[1])
            proxy_task = asyncio.create_task(main_async(args))
            try:
                for _ in range(30):
                    try:
                        reader, writer = await asyncio.open_connection('127.0.0.1', port)
                        break
                    except OSError:
                        await asyncio.sleep(0.02)
                writer.write(b'x')
                await writer.drain()
                self.assertTrue(await asyncio.to_thread(received.wait, 2))
                self.assertEqual(calls, ['search'])
                writer.close()
                await writer.wait_closed()
                await asyncio.sleep(0.05)
            finally:
                proxy_task.cancel()
                await asyncio.gather(proxy_task, return_exceptions=True)
                upstream.close()
                await upstream.wait_closed()
                await asyncio.to_thread(gateway.shutdown)
                gateway.server_close()
                thread.join()

    async def test_real_bidirectional_tcp_and_result_observation(self):
        request = frame({'msg': 'ipc_mark', 'value': 10})
        response = frame({'msg': 'ipc_algorithm_test', 'algorithm_name': 'test-SSVEP',
                          'result_args': {'data': 2}})
        received = []

        async def platform(reader, writer):
            received.append(await reader.readexactly(len(request)))
            writer.write(response[:2])
            await writer.drain()
            writer.write(response[2:])
            await writer.drain()
            await reader.read()
            writer.close()

        upstream = await asyncio.start_server(platform, '127.0.0.1', 0)
        port = upstream.sockets[0].getsockname()[1]
        events = []
        proxy = await asyncio.start_server(
            lambda r, w: proxy_connection(r, w, '127.0.0.1', port, events.append), '127.0.0.1', 0)
        try:
            reader, writer = await asyncio.open_connection('127.0.0.1', proxy.sockets[0].getsockname()[1])
            writer.write(request)
            await writer.drain()
            self.assertEqual(await asyncio.wait_for(reader.readexactly(len(response)), 2), response)
            writer.close()
            await writer.wait_closed()
            await asyncio.sleep(0.05)
            self.assertEqual(received, [request])
            self.assertEqual([event['result_index'] for event in events], [2])
        finally:
            proxy.close()
            upstream.close()
            await proxy.wait_closed()
            await upstream.wait_closed()
