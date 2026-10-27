"""Typed handshake policy and shell integration; default tests have no ROS/CAN."""
import importlib.util
import json
import os
from pathlib import Path
import subprocess
import sys
from types import SimpleNamespace

import pytest

HELPER=Path(os.environ.get('PIPER_MOTION_HELPER_UNDER_TEST',
    str(Path.home()/'piper_motion_handshake.py')))
ENTRY=Path(os.environ.get('BRAIN_ROBOT_TEST_STARTUP_SCRIPT',
    str(Path.home()/'start_brain_robot_cube_real.sh')))
spec=importlib.util.spec_from_file_location('typed_motion_reply',HELPER)
helper=importlib.util.module_from_spec(spec);spec.loader.exec_module(helper)


class Transport:
    def __init__(self,replies=(True,True),reply_delay=0.,discovery_delay=0.):
        self.now=0.;self.replies=iter(replies);self.reply_delay=reply_delay
        self.discovery_delay=discovery_delay;self.calls=[];self.events=[]
    def ready(self,service):return self.now>=self.discovery_delay
    def send(self,service):
        self.calls.append(service);sent=self.now;response=next(self.replies)
        return SimpleNamespace(done=lambda:self.now-sent>=self.reply_delay,
            result=lambda:SimpleNamespace(success=response,message='explicit response'))
    def spin(self,seconds):self.now+=seconds
    def event(self,event,service,**details):self.events.append(dict(event=event,service=service,**details))


@pytest.mark.parametrize('delay',[0.,6.,12.])
def test_late_typed_response_waits_same_request_not_duplicate(delay):
    t=Transport(reply_delay=delay,discovery_delay=2.)
    assert helper.perform(t,lambda:False,t.event,clock=lambda:t.now)
    assert t.calls==[helper.GATE,helper.ARM]
    assert [e['success'] for e in t.events if e['event']=='RESPONSE_RECEIVED']==[True,True]


def test_missing_reply_does_not_resend_or_send_arm():
    t=Transport(reply_delay=100.)
    with pytest.raises(RuntimeError,match='DEADLINE'):
        helper.perform(t,lambda:False,t.event,clock=lambda:t.now,timeout_s=.5)
    assert t.calls==[helper.GATE]


def test_explicit_negative_retains_original_three_attempts_only():
    t=Transport(replies=(False,False,False))
    assert not helper.perform(t,lambda:False,t.event,clock=lambda:t.now)
    assert t.calls==[helper.GATE]*3


def test_negative_arm_can_retry_but_timeout_cannot():
    t=Transport(replies=(True,False,True,True))
    assert helper.perform(t,lambda:False,t.event,clock=lambda:t.now)
    assert t.calls==[helper.GATE,helper.ARM]*2


@pytest.mark.parametrize('when',[0.,.3,1.1])
def test_stop_prevents_next_request(when):
    t=Transport(reply_delay=1.)
    with pytest.raises(RuntimeError,match='STOPPED'):
        helper.perform(t,lambda:t.now>=when,t.event,clock=lambda:t.now)
    assert len(t.calls)<=1 if when<=1. else len(t.calls)==2


def report(token='current'):
    return dict(schema='PIPER_MOTION_REPLY_V1',token=token,success=True,
        reason='TYPED_GATE_AND_ARM_ACKNOWLEDGED',events=[
            dict(event='RESPONSE_RECEIVED',service=s,success=True) for s in (helper.GATE,helper.ARM)])


def test_atomic_private_report_validates_and_does_not_overwrite(tmp_path):
    path=tmp_path/'result.json';helper.publish_result(path,report())
    assert helper.validate_report(path,'current')
    before=path.read_bytes()
    with pytest.raises(RuntimeError,match='ALREADY_EXISTS'):helper.publish_result(path,report('other'))
    assert path.read_bytes()==before
    assert not helper.validate_report(path,'other')


@pytest.mark.parametrize('change',['false','string','int_reply','wrong_order','missing_arm','schema','bad_events'])
def test_invalid_or_partial_report_never_authorizes_motion(tmp_path,change):
    value=report()
    if change=='false':value['success']=False
    if change=='string':value['success']='True'
    if change=='int_reply':value['events'][-1]['success']=1
    if change=='wrong_order':value['events'].reverse()
    if change=='missing_arm':value['events'].pop()
    if change=='schema':value['schema']='wrong'
    if change=='bad_events':value['events']=['success=True']
    path=tmp_path/'result.json';helper.publish_result(path,value)
    assert not helper.validate_report(path,'current')


@pytest.mark.parametrize('kind',['symlink','public','hardlink'])
def test_untrusted_report_file_rejected(tmp_path,kind):
    path=tmp_path/'result.json';helper.publish_result(path,report())
    if kind=='symlink':
        link=tmp_path/'link';link.symlink_to(path)
        with pytest.raises(OSError):helper.validate_report(link,'current')
    elif kind=='public':
        path.chmod(0o644);assert not helper.validate_report(path,'current')
    else:
        os.link(path,tmp_path/'second');assert not helper.validate_report(path,'current')


def function(name):
    source=ENTRY.read_text();begin=source.index(name+'() {')
    return source[begin:source.index('\n}\n',begin)+3]


@pytest.fixture
def shell_rig(tmp_path):
    ros2=tmp_path/'ros2'
    ros2.write_text('''#!/bin/bash
echo driver_enable_once >> "$TRACE"
echo 'enable_response=True'
if [[ "${HANG_DRIVER:-0}" == 1 ]]; then sleep 1; fi
''')
    ros2.chmod(0o700)
    fake=tmp_path/'fake_helper.py'
    fake.write_text('''import importlib.util,os,sys,time,signal
from pathlib import Path
spec=importlib.util.spec_from_file_location('actual_helper',os.environ['ACTUAL_HELPER'])
h=importlib.util.module_from_spec(spec);spec.loader.exec_module(h)
if sys.argv[1]=='validate':sys.argv=sys.argv[:];raise SystemExit(h.main())
report=Path(sys.argv[sys.argv.index('--report')+1]);token=sys.argv[sys.argv.index('--token')+1]
with open(os.environ['TRACE'],'a') as f:f.write('typed_gate_arm_once\\n')
events=[dict(event='RESPONSE_RECEIVED',service=s,success=True) for s in (h.GATE,h.ARM)]
if os.environ.get('MODE')=='no_report':raise SystemExit(137)
value=dict(schema='PIPER_MOTION_REPLY_V1',token=token,success=True,reason='TYPED_GATE_AND_ARM_ACKNOWLEDGED',events=events)
if os.environ.get('MODE')=='wrong_token':value['token']='old'
if os.environ.get('MODE')=='negative':value['success']=False
if os.environ.get('MODE')=='veto':Path(os.environ['LOG_DIR'],'external_stop.json').write_text('{}')
h.publish_result(report,value)
if os.environ.get('MODE')=='slow_teardown':
 signal.signal(signal.SIGTERM,signal.SIG_IGN)
 time.sleep(10)
''')
    env={**os.environ,'MOTION_HANDSHAKE_HELPER':str(fake),'ACTUAL_HELPER':str(HELPER),
        'LOG_DIR':str(tmp_path),'RUNTIME_SUPERVISOR_DIR':str(tmp_path),'TRACE':str(tmp_path/'trace'),
        'PATH':str(tmp_path)+':/usr/bin:/bin'}
    body='set -Eeuo pipefail\n'+function('stop_motion_handshake_worker')+function('enable_physical_motion')
    body=body.replace('timeout -k 2s 40s','timeout -k .1s 3s')
    body=body.replace('timeout -k 2s 8s','timeout -k .1s .15s')
    body+='''
center_process_healthy() { return 0; }
MOTION_ARMED=0
trap stop_motion_handshake_worker EXIT
if enable_physical_motion; then r=0; else r=$?; fi
echo "FINAL_RESULT $r $MOTION_ARMED"
exit "$r"
'''
    return tmp_path,body,env


@pytest.mark.parametrize('mode,passed',[('normal',True),('slow_teardown',True),
    ('wrong_token',False),('negative',False),('veto',False),('no_report',False)])
def test_actual_shell_requires_this_call_reply_not_client_exit_or_log_text(shell_rig,mode,passed):
    root,body,env=shell_rig
    run=subprocess.run(['bash','-c',body],env={**env,'MODE':mode},capture_output=True,text=True,timeout=5)
    assert (run.returncode==0)==passed,run.stdout+run.stderr
    assert f'FINAL_RESULT {0 if passed else 1} {1 if passed else 0}' in run.stdout
    assert (root/'trace').read_text().splitlines()==['driver_enable_once','typed_gate_arm_once']


def test_hung_original_enable_cli_preserves_output_and_sends_once(shell_rig):
    root,body,env=shell_rig
    run=subprocess.run(['bash','-c',body],env={**env,'HANG_DRIVER':'1'},capture_output=True,text=True,timeout=5)
    assert run.returncode==0,run.stdout+run.stderr
    log,=root.glob('motion_handshake.*/enable_cli.log')
    assert 'exit_code=124' in log.read_text() and 'enable_response=True' in log.read_text()
    assert (root/'trace').read_text().splitlines()==['driver_enable_once','typed_gate_arm_once']


def test_preexisting_stop_prevents_enable_and_handshake(shell_rig):
    root,body,env=shell_rig
    (root/'external_stop.json').write_text('{}')
    run=subprocess.run(['bash','-c',body],env=env,capture_output=True,text=True,timeout=3)
    assert run.returncode!=0 and not (root/'trace').exists()


def test_health_loss_after_reply_cannot_authorize_motion(shell_rig):
    root,body,env=shell_rig
    body=body.replace('center_process_healthy() { return 0; }',
        'center_process_healthy() { ! test -f "$LOG_DIR/health_lost"; }')
    fake=Path(env['MOTION_HANDSHAKE_HELPER'])
    source=fake.read_text().replace('h.publish_result(report,value)',
        'Path(os.environ["LOG_DIR"],"health_lost").touch()\nh.publish_result(report,value)')
    fake.write_text(source)
    run=subprocess.run(['bash','-c',body],env=env,capture_output=True,text=True,timeout=3)
    assert run.returncode!=0 and 'FINAL_RESULT 1 0' in run.stdout
