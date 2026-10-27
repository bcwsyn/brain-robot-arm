"""Single typed service reply and real shell wiring. Default: no ROS/CAN."""
import importlib.util
import json
import os
from pathlib import Path
import subprocess
import sys
from types import SimpleNamespace

import pytest

HELPER = Path('/home/johnwick/piper_trigger_reply.py')
ENTRY = Path('/home/johnwick/start_brain_robot_cube_real.sh')
BEFORE = Path('/home/johnwick/brain_robot_logs/visual_start_reply_20261024.vaMzix'
              '/before/start_brain_robot_cube_real.sh')
sys.path.insert(0, str(HELPER.parent))
spec = importlib.util.spec_from_file_location('actual_trigger_reply', HELPER)
helper = importlib.util.module_from_spec(spec)
spec.loader.exec_module(helper)


def function(text, name):
    start = text.index(name+'() {')
    return text[start:text.index('\n}\n', start)+3]


def normalize_visual_start_patch(text):
    from test_reset_completion_wait import normalize_reset_wait_patch
    text = normalize_reset_wait_patch(text)
    baseline = BEFORE.read_text()
    for name in ('stop_trigger_reply_worker', 'request_trigger_reply'):
        body = function(text, name)+'\n'
        assert text.count(body) == 1
        text = text.replace(body, '', 1)
    text = text.replace('TRIGGER_REPLY_PID=""\n', '', 1)
    text = text.replace('TRIGGER_REPLY_HELPER="$SCRIPT_DIR/piper_trigger_reply.py"\n', '', 1)
    text = text.replace('  stop_motion_handshake_worker\n  stop_trigger_reply_worker\n',
                        '  stop_motion_handshake_worker\n', 1)
    current = function(text, 'start_visual_sequence')
    old = function(baseline, 'start_visual_sequence')
    suffix = '  local deadline=$((SECONDS + ${BRAIN_ROBOT_PREPARE_WAIT_SECONDS:-320}))'
    # Only the request/ack prefix changes. All original completion checks remain.
    text = text.replace(current, old[:old.index(suffix)]+current[current.index(suffix):], 1)
    return text


def test_exact_entry_scope_and_original_completion_checks():
    before, after = BEFORE.read_text(), ENTRY.read_text()
    assert normalize_visual_start_patch(after) == before
    name = 'start_visual_sequence'
    marker = '  local deadline=$((SECONDS + ${BRAIN_ROBOT_PREPARE_WAIT_SECONDS:-320}))'
    a, b = function(before,name), function(after,name)
    assert a[a.index(marker):] == b[b.index(marker):]
    assert 'request_trigger_reply /visual_search_controller/start' in b
    assert 'ros2 service call /visual_search_controller/start' not in b
    assert 'stop_trigger_reply_worker' in function(after,'cleanup')
    assert function(after,'request_zero_reset') == function(before,'request_zero_reset')
    assert function(after,'resume_frozen_sequence') == function(before,'resume_frozen_sequence')
    assert function(after,'resume_current_visual_sequence') == function(before,'resume_current_visual_sequence')


class Transport:
    def __init__(self, discovery=0., delay=0., success=True, message='accepted'):
        self.now=0.;self.discovery=discovery;self.delay=delay;self.success=success;self.message=message
        self.calls=[];self.events=[]
    def ready(self, service): return self.now>=self.discovery
    def send(self, service):
        self.calls.append(service);sent=self.now
        return SimpleNamespace(done=lambda:self.now-sent>=self.delay,
            result=lambda:SimpleNamespace(success=self.success,message=self.message))
    def spin(self, seconds): self.now+=seconds
    def event(self, kind, service, **details):
        self.events.append(dict(event=kind,service=service,**details))


@pytest.mark.parametrize('discovery,reply', [(0.,0.),(900.,900.),(1.,60.)])
def test_same_future_waits_without_repeating_or_task_deadline(discovery,reply):
    t=Transport(discovery,reply)
    assert helper.perform(t,lambda:False,t.event)
    assert t.calls==[helper.SERVICE]
    assert [e['event'] for e in t.events]==['DISCOVERY_WAIT','REQUEST_SENT','RESPONSE_RECEIVED']


@pytest.mark.parametrize('when,calls', [(0.,0),(.2,0),(2.,1)])
def test_stop_during_discovery_or_pending_request_never_retries(when,calls):
    t=Transport(discovery=1.,delay=100.)
    with pytest.raises(RuntimeError,match='STOPPED'):
        helper.perform(t,lambda:t.now>=when,t.event)
    assert len(t.calls)==calls


def test_negative_is_not_retried_and_invalid_types_cannot_authorize():
    t=Transport(success=False)
    assert not helper.perform(t,lambda:False,t.event)
    assert t.calls==[helper.SERVICE]
    for success,message in ((1,'ok'),('True','ok'),(True,123)):
        t=Transport(success=success,message=message)
        with pytest.raises(RuntimeError,match='INVALID_TYPED'):
            helper.perform(t,lambda:False,t.event)
        assert t.calls==[helper.SERVICE]
    with pytest.raises(ValueError,match='NOT_ALLOWED'):
        helper.perform(t,lambda:False,t.event,'/other')


def report(token='current',success=True):
    t=Transport(success=success)
    helper.perform(t,lambda:False,t.event)
    return dict(schema='PIPER_TRIGGER_REPLY_V1',token=token,service=helper.SERVICE,
        success=success,reason='TYPED_TRIGGER_ACKNOWLEDGED' if success else 'EXPLICIT_NEGATIVE_REPLY',
        events=t.events)


@pytest.mark.parametrize('change',['none','token','service','schema','negative','int','duplicate',
                                   'partial','bad_events','public','hardlink','symlink'])
def test_private_current_single_typed_reply_only(tmp_path,change):
    data=report();path=tmp_path/'result.json'
    if change=='token':data['token']='old'
    if change=='service':data['service']='/other'
    if change=='schema':data['schema']='wrong'
    if change=='negative':data=report(success=False)
    if change=='int':data['events'][-1]['success']=1
    if change=='duplicate':data['events'].insert(1,data['events'][1].copy())
    if change=='partial':data['events'].pop()
    if change=='bad_events':data['events']=['success=True']
    helper.publish_result(path,data)
    if change=='public':path.chmod(0o644)
    if change=='hardlink':os.link(path,tmp_path/'second')
    if change=='symlink':
        link=tmp_path/'link';link.symlink_to(path)
        with pytest.raises(OSError):helper.validate_report(link,'current')
        return
    assert helper.validate_report(path,'current') == (change=='none')
    assert not helper.validate_report(path,'current','/other')


@pytest.fixture
def shell_rig(tmp_path):
    fake=tmp_path/'fake.py'
    fake.write_text('''import os,sys,time,signal
from pathlib import Path
sys.path.insert(0,'/home/johnwick')
import piper_trigger_reply as h
if sys.argv[1]=='validate':raise SystemExit(h.main())
p=Path(sys.argv[sys.argv.index('--report')+1]);token=sys.argv[sys.argv.index('--token')+1]
Path(os.environ['TRACE']).write_text('request_once\\n')
mode=os.environ.get('MODE','normal')
if mode=='no_report':raise SystemExit(137)
if mode=='late_reply':time.sleep(.4)
if mode=='pending_stop':
 time.sleep(.1);Path(os.environ['LOG_DIR'],'external_stop.json').touch();time.sleep(60)
events=[dict(event=k,service=h.SERVICE) for k in ('DISCOVERY_WAIT','REQUEST_SENT','RESPONSE_RECEIVED')]
events[-1].update(success=(mode!='negative'),message='formal fixture response')
value=dict(schema='PIPER_TRIGGER_REPLY_V1',service=h.SERVICE,token=token,success=(mode!='negative'),
 reason='EXPLICIT_NEGATIVE_REPLY' if mode=='negative' else 'TYPED_TRIGGER_ACKNOWLEDGED',events=events)
if mode=='wrong_token':value['token']='old'
if mode=='veto':Path(os.environ['LOG_DIR'],'external_stop.json').touch()
if mode=='health_lost':Path(os.environ['LOG_DIR'],'health_lost').touch()
h.publish_result(p,value)
if mode=='slow_teardown':signal.signal(signal.SIGTERM,signal.SIG_IGN);time.sleep(60)
''')
    text=ENTRY.read_text()
    body='set -Eeuo pipefail\n'+function(text,'stop_trigger_reply_worker')+'\n'+function(text,'request_trigger_reply')
    body+='''
TRIGGER_REPLY_PID=''
center_process_healthy() { ! test -f "$LOG_DIR/health_lost"; }
trap stop_trigger_reply_worker EXIT
if request_trigger_reply /visual_search_controller/start; then result=0; else result=$?; fi
echo "FINAL_RESULT $result PID=$TRIGGER_REPLY_PID"
exit "$result"
'''
    env={**os.environ,'TRIGGER_REPLY_HELPER':str(fake),'LOG_DIR':str(tmp_path),
         'RUNTIME_SUPERVISOR_DIR':str(tmp_path),'TRACE':str(tmp_path/'trace')}
    return tmp_path,body,env


@pytest.mark.parametrize('mode,passed',[('normal',True),('slow_teardown',True),('late_reply',True),
    ('negative',False),('wrong_token',False),('veto',False),('health_lost',False),
    ('no_report',False),('pending_stop',False)])
def test_actual_shell_ack_is_independent_of_client_exit_and_respects_stop(shell_rig,mode,passed):
    root,body,env=shell_rig
    run=subprocess.run(['bash','-c',body],env={**env,'MODE':mode},
        capture_output=True,text=True,timeout=6)
    assert (run.returncode==0)==passed, run.stdout+run.stderr
    assert f'FINAL_RESULT {0 if passed else 1} PID=' in run.stdout
    assert (root/'trace').read_text()=='request_once\n'


def test_preexisting_stop_sends_no_request(shell_rig):
    root,body,env=shell_rig
    (root/'external_stop.json').touch()
    run=subprocess.run(['bash','-c',body],env=env,capture_output=True,text=True,timeout=3)
    assert run.returncode!=0 and not (root/'trace').exists()


@pytest.mark.skipif(os.environ.get('PIPER_TRIGGER_DDS_TEST')!='1',
                   reason='explicit isolated domain 79 only; no hardware')
def test_real_dds_delayed_reply_and_stalled_teardown(tmp_path):
    assert os.environ.get('ROS_DOMAIN_ID')=='79'
    import threading
    import time
    import rclpy
    from rclpy.executors import MultiThreadedExecutor
    from std_srvs.srv import Trigger
    rclpy.init(args=[])
    server=rclpy.create_node('isolated_trigger_reply_server')
    calls=[]
    def callback(request,response):
        calls.append(time.monotonic())
        time.sleep(6.)
        response.success=True;response.message='isolated delayed formal reply'
        return response
    service=server.create_service(Trigger,helper.SERVICE,callback)
    executor=MultiThreadedExecutor(num_threads=2)
    executor.add_node(server)
    worker=threading.Thread(target=executor.spin)
    worker.start()
    wrapper=tmp_path/'slow_teardown.py'
    wrapper.write_text('''import sys,time
sys.path.insert(0,'/home/johnwick')
import rclpy
import piper_trigger_reply as h
def slow_shutdown():time.sleep(60)
rclpy.shutdown=slow_shutdown
raise SystemExit(h.main())
''')
    text=ENTRY.read_text()
    body='set -Eeuo pipefail\n'+function(text,'stop_trigger_reply_worker')+'\n'+function(text,'request_trigger_reply')
    body+='''
TRIGGER_REPLY_PID=''
center_process_healthy() { return 0; }
trap stop_trigger_reply_worker EXIT
request_trigger_reply /visual_search_controller/start
'''
    try:
        started=time.monotonic()
        run=subprocess.run(['bash','-c',body],env={**os.environ,
            'TRIGGER_REPLY_HELPER':str(wrapper),'LOG_DIR':str(tmp_path),
            'RUNTIME_SUPERVISOR_DIR':str(tmp_path)},capture_output=True,text=True,timeout=15)
        assert run.returncode==0,run.stdout+run.stderr
        assert len(calls)==1 and 6.<=time.monotonic()-started<15.
        path,=tmp_path.glob('trigger_reply.*/result.json')
        report=json.loads(path.read_text())
        assert helper.validate_report(path,report['token'])
        assert report['events'][-1]['message']=='isolated delayed formal reply'
    finally:
        executor.shutdown(timeout_sec=2.)
        worker.join(timeout=2.)
        server.destroy_node()
        rclpy.shutdown()
