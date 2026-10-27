#!/usr/bin/env python3
"""Single typed visual-start reply, committed before disposable DDS teardown.

No retries of a pending/negative request. No trajectories or other services.
The parent retains task-health/stop supervision and observation completion.
"""
import argparse
import json
import os
from pathlib import Path
import signal
import stat
import time

from piper_motion_handshake import publish_result

SERVICE = '/visual_search_controller/start'


def perform(transport, stopped, event, service=SERVICE):
    if service != SERVICE:
        raise ValueError('SERVICE_NOT_ALLOWED')
    def check():
        if stopped():
            raise RuntimeError('STOPPED')
    check()
    event('DISCOVERY_WAIT', service)
    while not transport.ready(service):
        check()
        transport.spin(.05)
    check()
    future = transport.send(service)
    event('REQUEST_SENT', service)
    while not future.done():
        check()
        transport.spin(.05)
    check()
    response = future.result()
    if response is None or type(response.success) is not bool or not isinstance(response.message, str):
        raise RuntimeError('INVALID_TYPED_RESPONSE')
    event('RESPONSE_RECEIVED', service, success=response.success, message=response.message)
    check()
    return response.success


def validate_report(path, token, service=SERVICE):
    if service != SERVICE:
        return False
    fd = os.open(path, os.O_RDONLY | os.O_NOFOLLOW)
    with os.fdopen(fd) as stream:
        info = os.fstat(stream.fileno())
        if (not stat.S_ISREG(info.st_mode) or info.st_uid != os.geteuid() or
                info.st_nlink != 1 or info.st_mode & 0o077 or not 0 < info.st_size <= 32768):
            return False
        report = json.load(stream)
    if not isinstance(report, dict) or not isinstance(report.get('events'), list):
        return False
    events = report['events']
    if any(not isinstance(e, dict) for e in events):
        return False
    return (report.get('schema') == 'PIPER_TRIGGER_REPLY_V1' and
        report.get('token') == token and report.get('service') == service and
        report.get('success') is True and report.get('reason') == 'TYPED_TRIGGER_ACKNOWLEDGED' and
        [e.get('event') for e in events] == ['DISCOVERY_WAIT','REQUEST_SENT','RESPONSE_RECEIVED'] and
        all(e.get('service') == service for e in events) and
        events[-1].get('success') is True and isinstance(events[-1].get('message'), str))


def run(args):
    import rclpy
    from rclpy.signals import SignalHandlerOptions
    from std_srvs.srv import Trigger
    events, stop, started = [], [False], time.monotonic()
    report = dict(schema='PIPER_TRIGGER_REPLY_V1', token=args.token, service=args.service,
                  success=False, reason='UNFINISHED', events=events)
    for sig in (signal.SIGTERM, signal.SIGINT):
        signal.signal(sig, lambda *_: stop.__setitem__(0, True))
    def stopped():
        return (stop[0] or not rclpy.ok() or
                (args.veto is not None and (args.veto.exists() or args.veto.is_symlink())))
    def event(kind, service, **details):
        value = dict(event=kind, service=service, elapsed_s=time.monotonic()-started, **details)
        events.append(value)
        print(json.dumps(value, ensure_ascii=False), flush=True)
    node = client = future = None
    try:
        if args.report.exists() or args.report.is_symlink():
            raise RuntimeError('REPORT_ALREADY_EXISTS')
        rclpy.init(args=[], signal_handler_options=SignalHandlerOptions.NO)
        node = rclpy.create_node('piper_trigger_reply_'+str(os.getpid()))
        client = node.create_client(Trigger, args.service)
        class Transport:
            def ready(self, service):
                return client.service_is_ready()
            def send(self, service):
                nonlocal future
                future = client.call_async(Trigger.Request())
                return future
            def spin(self, seconds):
                rclpy.spin_once(node, timeout_sec=seconds)
        report['success'] = perform(Transport(), stopped, event, args.service)
        report['reason'] = ('TYPED_TRIGGER_ACKNOWLEDGED' if report['success']
                            else 'EXPLICIT_NEGATIVE_REPLY')
        if stopped():
            report.update(success=False, reason='STOPPED')
    except Exception as error:
        report.update(success=False, reason=str(error))
    finally:
        if client is not None and future is not None and not future.done():
            client.remove_pending_request(future)
        report['elapsed_s'] = time.monotonic()-started
        # No further requests after this terminal commit, even if shutdown hangs.
        publish_result(args.report, report)
        print(json.dumps(dict(event='RESULT_PUBLISHED',success=report['success'],
                              reason=report['reason'])), flush=True)
        if node is not None:
            node.destroy_node()
        if rclpy.ok():
            rclpy.shutdown()
    return 0 if report['success'] else 2


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action', choices=('run','validate'))
    parser.add_argument('--service', choices=(SERVICE,), required=True)
    parser.add_argument('--report', type=Path, required=True)
    parser.add_argument('--token', required=True)
    parser.add_argument('--veto', type=Path)
    args = parser.parse_args()
    if args.action == 'validate':
        try:
            passed = validate_report(args.report, args.token, args.service)
        except (OSError, ValueError, TypeError, KeyError):
            passed = False
        return 0 if passed else 2
    return run(args)


if __name__ == '__main__':
    raise SystemExit(main())
