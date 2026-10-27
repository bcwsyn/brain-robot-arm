"""Normalized BCI TCP gateway. Vendor protocol is deliberately not assumed.

Default backend only acknowledges commands; --ros calls the existing ROS services.
One UTF-8 JSON line per connection, one JSON response. No automatic retries.
"""
import argparse
import collections
import hmac
import json
import math
import os
import socketserver
import threading
import time

SERVICES = {
    'search': '/visual_search_controller/start',
    'grasp': '/grasp_lift_executor/execute',
}


class DryRun:
    def status(self):
        return {'mode': 'dry_run', 'visual_state': 'UNCONNECTED'}

    def run(self, command):
        return {'success': True, 'message': 'Recorded only; no robot command sent.'}


class RosBackend:
    def __init__(self):
        import rclpy
        from rclpy.node import Node
        from std_msgs.msg import String, Bool
        from std_srvs.srv import Trigger
        rclpy.init()
        self.node = Node('hybridbci_task_gateway')
        self.trigger = Trigger
        self.bool_type = Bool
        self.clients = {k: self.node.create_client(Trigger, v)
                        for k, v in SERVICES.items()}
        self.stop_client = self.node.create_client(Trigger, '/visual_search_controller/stop')
        self.estop = self.node.create_publisher(Bool, '/brain_robot_control/emergency_stop', 10)
        self.state = {}
        self.lock = threading.Lock()
        self.subscriptions = []
        for name, topic in [('visual_state', '/brain_robot_visual_control/state'),
                            ('grasp_state', '/brain_robot_grasp/state')]:
            self.subscriptions.append(self.node.create_subscription(
                String, topic, lambda msg, n=name: self.update(n, msg.data), 10))
        threading.Thread(target=rclpy.spin, args=(self.node,), daemon=True).start()

    def update(self, name, value):
        with self.lock:
            self.state[name] = (value, time.monotonic())

    def status(self):
        with self.lock:
            result = {'mode': 'ros'}
            for key, (value, stamp) in self.state.items():
                result[key] = value
                result[key + '_age_s'] = round(time.monotonic() - stamp, 3)
            return result

    def call(self, client):
        if not client.wait_for_service(timeout_sec=1):
            return {'success': False, 'message': 'ROS service unavailable'}
        future = client.call_async(self.trigger.Request())
        done = threading.Event()
        future.add_done_callback(lambda _: done.set())
        if not done.wait(8):
            # A timed-out request may have reached ROS: never auto retry it.
            return {'success': False, 'message': 'ROS response timed out; execution outcome unknown; do not retry automatically'}
        result = future.result()
        return {'success': result.success, 'message': result.message}

    def run(self, command):
        if command == 'stop':
            self.estop.publish(self.bool_type(data=True))
            return self.call(self.stop_client)
        if command == 'grasp':
            state = self.status()
            if state.get('visual_state') != 'GRASP_READY' or state.get('visual_state_age_s', 999) > 2:
                return {'success': False, 'message': 'Fresh GRASP_READY required'}
        return self.call(self.clients[command])


class Gateway:
    def __init__(self, token, backend):
        self.token = token
        self.backend = backend
        self.seen = collections.OrderedDict()
        self.last_motion = float('-inf')

    def handle(self, msg):
        if not isinstance(msg, dict):
            raise ValueError('JSON object required')
        if not isinstance(msg.get('token'), str) or not hmac.compare_digest(msg['token'], self.token):
            raise ValueError('Invalid token')
        command = msg.get('command')
        if command not in ('status', 'search', 'grasp', 'stop'):
            raise ValueError('Unknown command')
        if command == 'status':
            return {'success': True, **self.backend.status()}
        ident = msg.get('id')
        if not isinstance(ident, str) or not 1 <= len(ident) <= 128:
            raise ValueError('Bounded command id required')
        stamp = msg.get('timestamp')
        if type(stamp) not in (float, int) or not math.isfinite(stamp) or not -2 <= time.time() - stamp <= 5:
            raise ValueError('Stale or invalid timestamp')
        if msg.get('paradigm') not in ('P300', 'SSVEP', 'manual'):
            raise ValueError('Unknown paradigm')
        if ident in self.seen:
            raise ValueError('Duplicate command id')
        if command != 'stop' and time.monotonic() - self.last_motion < 3:
            raise ValueError('Motion command cooldown')
        self.seen[ident] = True
        while len(self.seen) > 4096:
            self.seen.popitem(last=False)
        if command != 'stop':
            self.last_motion = time.monotonic()
        return {'id': ident, 'command': command, **self.backend.run(command), **self.backend.status()}


class Handler(socketserver.StreamRequestHandler):
    def handle(self):
        self.connection.settimeout(2)
        try:
            line = self.rfile.readline(4097)
            if len(line) > 4096 or not line.endswith(b'\n'):
                raise ValueError('Expected JSON line, maximum 4096 bytes')
            msg = json.loads(line)
            # A single server serializes command processing and replay checks.
            result = self.server.gateway.handle(msg)
        except Exception as exc:
            result = {'success': False, 'message': str(exc)}
        try:
            self.wfile.write((json.dumps(result, ensure_ascii=False) + '\n').encode())
        except OSError:
            pass


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--host', default='127.0.0.1')
    parser.add_argument('--port', type=int, default=8765)
    parser.add_argument('--ros', action='store_true', help='Dispatch ROS services; requires sourced ROS environment')
    args = parser.parse_args()
    token = os.environ.get('BCI_BRIDGE_TOKEN', '')
    if len(token) < 16:
        parser.error('Set BCI_BRIDGE_TOKEN to at least 16 characters')
    backend = RosBackend() if args.ros else DryRun()
    with socketserver.TCPServer((args.host, args.port), Handler) as server:
        server.gateway = Gateway(token, backend)
        print(f'Listening on {args.host}:{args.port}; mode={backend.status()["mode"]}', flush=True)
        server.serve_forever()


if __name__ == '__main__':
    main()
