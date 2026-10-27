import json
import socket
import socketserver
import threading
import time
import unittest
import uuid

from gateway import Gateway, DryRun, Handler

TOKEN = 'local-test-token-123456789'


def message(command='search', **overrides):
    value = dict(token=TOKEN, command=command, id=str(uuid.uuid4()),
                 timestamp=time.time(), paradigm='SSVEP')
    return {**value, **overrides}


class GatewayTests(unittest.TestCase):
    def test_dry_run_does_not_claim_robot_execution(self):
        result = Gateway(TOKEN, DryRun()).handle(message())
        self.assertTrue(result['success'])
        self.assertEqual(result['mode'], 'dry_run')
        self.assertEqual(result['visual_state'], 'UNCONNECTED')

    def test_auth_freshness_and_unknown_commands(self):
        for override in [dict(token='wrong'), dict(timestamp=time.time() - 10),
                         dict(timestamp=float('nan')), dict(timestamp=True),
                         dict(command='enable'), dict(paradigm='unknown'), dict(id=7)]:
            with self.subTest(override=override), self.assertRaises(ValueError):
                Gateway(TOKEN, DryRun()).handle(message(**override))

    def test_replay_and_cooldown_but_stop_allowed(self):
        gateway = Gateway(TOKEN, DryRun())
        msg = message()
        gateway.handle(msg)
        with self.assertRaisesRegex(ValueError, 'Duplicate'):
            gateway.handle(msg)
        with self.assertRaisesRegex(ValueError, 'cooldown'):
            gateway.handle(message('grasp'))
        self.assertTrue(gateway.handle(message('stop'))['success'])

    def test_real_tcp_fragmentation_and_rejection(self):
        with socketserver.TCPServer(('127.0.0.1', 0), Handler) as server:
            server.gateway = Gateway(TOKEN, DryRun())
            worker = threading.Thread(target=server.serve_forever, daemon=True)
            worker.start()
            try:
                with socket.create_connection(server.server_address) as client:
                    data = (json.dumps(message()) + '\n').encode()
                    client.sendall(data[:11])
                    client.sendall(data[11:])
                    result = json.loads(client.makefile('rb').readline())
                    self.assertTrue(result['success'])
                for payload in [b'{broken}\n', b'x' * 4097, b'[]\n']:
                    with socket.create_connection(server.server_address) as client:
                        client.sendall(payload)
                        result = json.loads(client.makefile('rb').readline())
                        self.assertFalse(result['success'])
            finally:
                server.shutdown()
                worker.join()


if __name__ == '__main__':
    unittest.main()
