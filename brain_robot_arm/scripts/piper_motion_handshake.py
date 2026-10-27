#!/usr/bin/env python3
"""Typed replies for the existing enable_motion/arm sequence; no trajectories.

Success is published atomically before DDS teardown. A pending request is
never repeated; only explicit negative replies retain the original 3 tries.
"""
import argparse
import json
import os
from pathlib import Path
import signal
import stat
import tempfile
import time

GATE='/piper_jog_adapter/enable_motion'
ARM='/piper_jog_adapter/arm'


def perform(transport,stopped,event,clock=time.monotonic,timeout_s=35.):
    deadline=clock()+timeout_s
    def check():
        if stopped():raise RuntimeError('STOPPED')
        if clock()>=deadline:raise RuntimeError('HANDSHAKE_DEADLINE_EXCEEDED')
    def request(service):
        check();event('DISCOVERY_WAIT',service)
        while not transport.ready(service):
            check();transport.spin(.05)
        check();future=transport.send(service)
        event('REQUEST_SENT',service)
        while not future.done():
            check();transport.spin(.05)
        check();response=future.result()
        if response is None or type(response.success) is not bool:
            raise RuntimeError('INVALID_TYPED_RESPONSE')
        event('RESPONSE_RECEIVED',service,success=response.success,message=response.message)
        return response.success
    for attempt in range(1,4):
        event('ATTEMPT','',attempt=attempt)
        if request(GATE) and request(ARM):
            check();return True
        if attempt<3:
            until=clock()+1.
            while clock()<until:
                check();transport.spin(min(.05,until-clock()))
    return False


def publish_result(path,report):
    fd,temporary=tempfile.mkstemp(prefix='.motion_reply_',dir=path.parent)
    try:
        with os.fdopen(fd,'w') as stream:
            json.dump(report,stream,ensure_ascii=False);stream.flush();os.fsync(stream.fileno())
        if path.exists() or path.is_symlink():raise RuntimeError('REPORT_ALREADY_EXISTS')
        os.replace(temporary,path)  # Private unique call directory, one writer.
    finally:
        if os.path.exists(temporary):os.unlink(temporary)


def validate_report(path,token):
    fd=os.open(path,os.O_RDONLY|os.O_NOFOLLOW)
    with os.fdopen(fd) as stream:
        info=os.fstat(stream.fileno())
        if (not stat.S_ISREG(info.st_mode) or info.st_uid!=os.geteuid() or
                info.st_nlink!=1 or info.st_mode&0o077 or not 0<info.st_size<=32768):
            return False
        report=json.load(stream)
    if not isinstance(report,dict) or not isinstance(report.get('events'),list):return False
    if any(not isinstance(e,dict) for e in report['events']):return False
    replies=[e for e in report['events'] if e.get('event')=='RESPONSE_RECEIVED']
    return (report.get('schema')=='PIPER_MOTION_REPLY_V1' and
        report.get('token')==token and report.get('success') is True and
        report.get('reason')=='TYPED_GATE_AND_ARM_ACKNOWLEDGED' and
        len(replies)>=2 and
        [e.get('service') for e in replies[-2:]]==[GATE,ARM] and
        all(e.get('success') is True for e in replies[-2:]))


def run(args):
    import rclpy
    from rclpy.signals import SignalHandlerOptions
    from std_srvs.srv import Trigger
    events=[];stop=[False];started=time.monotonic()
    report=dict(schema='PIPER_MOTION_REPLY_V1',token=args.token,success=False,
                reason='UNFINISHED',events=events)
    for sig in (signal.SIGINT,signal.SIGTERM):
        signal.signal(sig,lambda *_:stop.__setitem__(0,True))
    def stopped():
        return (stop[0] or not rclpy.ok() or
            (args.veto is not None and (args.veto.exists() or args.veto.is_symlink())))
    def event(kind,service,**details):
        value=dict(event=kind,service=service,elapsed_s=time.monotonic()-started,**details)
        events.append(value);print(json.dumps(value,ensure_ascii=False),flush=True)
    node=None
    try:
        if args.report.exists() or args.report.is_symlink():
            raise RuntimeError('REPORT_ALREADY_EXISTS')
        rclpy.init(args=[],signal_handler_options=SignalHandlerOptions.NO)
        node=rclpy.create_node('piper_motion_reply_'+str(os.getpid()))
        clients={name:node.create_client(Trigger,name) for name in (GATE,ARM)}
        class Transport:
            def ready(self,name):return clients[name].service_is_ready()
            def send(self,name):return clients[name].call_async(Trigger.Request())
            def spin(self,seconds):rclpy.spin_once(node,timeout_sec=seconds)
        report['success']=perform(Transport(),stopped,event)
        report['reason']=('TYPED_GATE_AND_ARM_ACKNOWLEDGED' if report['success']
                          else 'THREE_EXPLICIT_NEGATIVE_REPLIES')
        if stopped():report.update(success=False,reason='STOPPED')
    except Exception as error:
        report.update(success=False,reason=str(error))
    finally:
        report['elapsed_s']=time.monotonic()-started
        # No requests may follow this terminal result, even if teardown stalls.
        publish_result(args.report,report)
        print(json.dumps(dict(event='RESULT_PUBLISHED',success=report['success'],
                              reason=report['reason']),ensure_ascii=False),flush=True)
        if node is not None:node.destroy_node()
        if rclpy.ok():rclpy.shutdown()
    return 0 if report['success'] else 2


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action',choices=('run','validate'))
    parser.add_argument('--report',type=Path,required=True)
    parser.add_argument('--token',required=True)
    parser.add_argument('--veto',type=Path)
    args=parser.parse_args()
    if args.action=='validate':
        try:passed=validate_report(args.report,args.token)
        except (OSError,ValueError,TypeError,KeyError):passed=False
        return 0 if passed else 2
    return run(args)


if __name__=='__main__':raise SystemExit(main())
