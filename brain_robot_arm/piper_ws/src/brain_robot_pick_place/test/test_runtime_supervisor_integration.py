"""Actual Bash supervisor + actual classifier, synthetic worker, NO ROS/CAN.

Checkpoint fixtures are opaque policy identities only: these tests do not
validate geometric model contents or represent physical recovery acceptance.
"""
import json
import os
from pathlib import Path
import signal
import subprocess
import time

import pytest

ENTRY=Path(os.environ.get('BRAIN_ROBOT_TEST_STARTUP_SCRIPT',
    str(Path.home()/'start_brain_robot_cube_real.sh')))
HELPER=Path(os.environ.get('BRAIN_ROBOT_TEST_RESUME_HELPER',
    str(Path.home()/'piper_runtime_can_resume.py')))


@pytest.fixture
def rig(tmp_path):
    watcher=tmp_path/'watcher.py'
    watcher.write_text('''#!/usr/bin/python3
from pathlib import Path
import os,sys,time
Path(sys.argv[1]).write_text(str(os.getpid()))
while True:time.sleep(.05)
''')
    watcher.chmod(0o700)
    worker=tmp_path/'worker.py'
    worker.write_text('''import json,sys
from pathlib import Path
root=Path(sys.argv[1]);i=int(sys.argv[2]);scenario=sys.argv[3];session=Path(sys.argv[4])
old=sys.argv[5];resume=sys.argv[6];trace=Path(sys.argv[7])
with trace.open('a') as f:f.write(json.dumps(dict(event='attempt',index=i,old=old,resume=resume))+'\\n')
if scenario in ('four','frozen_four'):
 if i>=4:raise SystemExit(0)
elif i>0 and scenario not in ('limit','frozen_limit'):raise SystemExit(0)
states=['WAITING_FOR_LEVEL_ALIGN']
visual='[visual_search_controller]: STATE -> PREPARE (START_AUTHORIZED)\\n'
if scenario not in ('observation','observation_exit1'):
 states+=['DEPTH_GUIDED_COARSE_APPROACH']
 visual+='[visual_search_controller]: STATE -> SEARCH (OBSERVE_POSE_REACHED)\\n'
if scenario in ('frozen','missing_frozen','frozen_limit','frozen_four'):
 states+=['AUTOMATIC_RGB_DESCENT']
 if scenario!='missing_frozen' and i==0:
  p=root/'frozen_model.checkpoint';p.write_text('opaque policy-only fixture\\n');p.chmod(0o600)
if scenario=='closed':states+=['CLOSING_GRIPPER']
if scenario=='unknown_stage':states+=['NEW_UNKNOWN_STAGE']
states+=['FAULT_ESTOP']
records=['STATE\\t'+s for s in states]
if scenario!='no_ack':records+=['CAN_FAULT_STOP']
if scenario=='operator':records+=['USER_SIGNAL']
(root/'runtime_recovery.journal').write_text('\\n'.join(records)+'\\n')
(root/'visual_stack.log').write_text(visual)
health='' if scenario=='noncan' else 'CAN_RX_STALLED_3S: stopped\\n'
if scenario=='crash':health+='REQUIRED_CONTROL_PROCESS_EXITED\\n'
(root/'can_health.log').write_text(health)
if scenario=='external':(session/'external_stop.json').write_text('{}')
raise SystemExit(137 if scenario=='killed' else 1 if scenario=='observation_exit1' else 75)
''')
    body='''
fail() { echo "$*" >&2; exit 71; }
cleanup() { printf '{"event":"cleanup","index":%s}\\n' "$RUNTIME_ATTEMPT" >> "$TRACE"; }
run_cube_attempt() {
  LOG_DIR="$LOG_ROOT/worker_$RUNTIME_ATTEMPT"; mkdir -p "$LOG_DIR"
  printf '%s\\n' "$LOG_DIR" > "$RUNTIME_SUPERVISOR_DIR/attempt_${RUNTIME_ATTEMPT}.logdir"
  /usr/bin/python3 "$WORKER" "$LOG_DIR" "$RUNTIME_ATTEMPT" "$SCENARIO" \
    "$RUNTIME_SUPERVISOR_DIR" "$FROZEN_RESUME_INPUT" "$RESUME_CURRENT_POSE" "$TRACE"
}
'''
    source=ENTRY.read_text()
    for name in ('can_resume_enabled','can_resume_budget_available',
                 'runtime_operator_stop','runtime_supervisor_cleanup','run_runtime_supervisor'):
        begin=source.index(name+'() {')
        body+='\n'+source[begin:source.index('\n}\n',begin)+3]
    env={**os.environ,'LOG_ROOT':str(tmp_path),'TRACE':str(tmp_path/'trace.jsonl'),
        'WORKER':str(worker),'RUNTIME_RECOVERY_HELPER':str(HELPER),
        'RUNTIME_STOP_OBSERVER':str(watcher),'CAN_AUTO_RESUME':'1','CAN_RESUME_MAX':'2',
        'RESUME_CURRENT_POSE':'0','P4_OPEN_LOOP':'0','DEPTH_ONLY_TARGET':'0',
        'STOP_AFTER_TARGET_ACQUIRED':'0','STARTUP_CHECK_ONLY':'0'}
    return tmp_path,body,env


def trace(root):
    return [json.loads(s) for s in (root/'trace.jsonl').read_text().splitlines()]


@pytest.mark.parametrize('scenario,success,attempts,mode',[
    ('observation',True,2,'0'),('observation_exit1',True,2,'0'),
    ('coarse',True,2,'1'),('frozen',True,2,'1'),('limit',False,3,'1'),
    ('frozen_limit',False,3,'1'),
    ('closed',False,1,None),('unknown_stage',False,1,None),
    ('missing_frozen',False,1,None),('no_ack',False,1,None),
    ('operator',False,1,None),('external',False,1,None),
    ('noncan',False,1,None),('crash',False,1,None),('killed',False,1,None)])
def test_original_supervisor_stage_and_veto_matrix(rig,scenario,success,attempts,mode):
    root,body,env=rig
    result=subprocess.run(['bash'],input='set -Eeuo pipefail\n'+body+'\nrun_runtime_supervisor',
        env={**env,'SCENARIO':scenario},capture_output=True,text=True,timeout=15)
    assert (result.returncode==0)==success,result.stdout+result.stderr
    rows=trace(root);runs=[r for r in rows if r['event']=='attempt']
    assert len(runs)==attempts
    assert rows==[row for i in range(attempts) for row in (
        runs[i],{'event':'cleanup','index':i})],rows
    assert all(r['resume']==mode for r in runs[1:])
    if scenario in ('frozen','frozen_limit'):
        assert runs[1]['old']==str(root/'worker_0/frozen_model.checkpoint')
        assert all(r['old']==runs[1]['old'] for r in runs[1:])
        decision=json.loads((root/'worker_0/runtime_recovery_decision.json').read_text())
        assert decision['resume_kind']=='frozen_model'
        assert not decision['model_contents_validated']
    elif scenario in ('observation','observation_exit1','coarse'):
        assert runs[1]['old']==''


@pytest.mark.parametrize('cancel',['signal','external_latch','observer_exit'])
def test_cancel_between_classification_and_retry_never_starts_second_worker(rig,cancel):
    root,body,env=rig
    with (root/'stdout.log').open('w') as output:
        process=subprocess.Popen(['bash'],stdin=subprocess.PIPE,
            stdout=output,stderr=subprocess.STDOUT,text=True,env={**env,'SCENARIO':'coarse'})
        process.stdin.write('set -Eeuo pipefail\n'+body+'\nrun_runtime_supervisor\n')
        process.stdin.close()
        try:
            deadline=time.monotonic()+5
            decision=root/'worker_0/runtime_recovery_decision.json'
            while not decision.exists():
                assert process.poll() is None
                assert time.monotonic()<deadline
                time.sleep(.01)
            assert json.loads(decision.read_text())['eligible']
            if cancel=='signal':process.send_signal(signal.SIGTERM)
            elif cancel=='external_latch':
                session,=root.glob('cube_supervisor_*')
                (session/'external_stop.json').write_text('{}')
            else:
                session,=root.glob('cube_supervisor_*')
                os.kill(int((session/'watcher.ready').read_text()),signal.SIGTERM)
            assert process.wait(timeout=5)!=0
        finally:
            if process.poll() is None:
                process.terminate();process.wait(timeout=5)
    assert [r['index'] for r in trace(root) if r['event']=='attempt']==[0]


@pytest.mark.parametrize('scenario,mode',[('four','1'),('frozen_four','1')])
def test_unlimited_supervisor_resumes_third_and_fourth_confirmed_fault(rig,scenario,mode):
    root,body,env=rig
    result=subprocess.run(['bash'],input='set -Eeuo pipefail\n'+body+'\nrun_runtime_supervisor',
        env={**env,'CAN_RESUME_MAX':'unlimited','SCENARIO':scenario},
        capture_output=True,text=True,timeout=15)
    assert result.returncode==0,result.stdout+result.stderr
    rows=trace(root);runs=[r for r in rows if r['event']=='attempt']
    assert [r['index'] for r in runs]==[0,1,2,3,4]
    assert rows==[row for i in range(5) for row in (runs[i],{'event':'cleanup','index':i})]
    assert all(r['resume']==mode for r in runs[1:])
    for i in range(4):
        decision=json.loads((root/f'worker_{i}/runtime_recovery_decision.json').read_text())
        assert decision['eligible'] and not decision['old_trajectory_replay']
    if scenario=='frozen_four':
        assert all(r['old']==str(root/'worker_0/frozen_model.checkpoint') for r in runs[1:])


@pytest.mark.parametrize('scenario',['closed','unknown_stage','missing_frozen','no_ack',
    'operator','external','noncan','crash','killed'])
def test_unlimited_budget_does_not_expand_fault_or_stage_authority(rig,scenario):
    root,body,env=rig
    result=subprocess.run(['bash'],input='set -Eeuo pipefail\n'+body+'\nrun_runtime_supervisor',
        env={**env,'CAN_RESUME_MAX':'unlimited','SCENARIO':scenario},
        capture_output=True,text=True,timeout=5)
    assert result.returncode!=0
    assert [r['index'] for r in trace(root) if r['event']=='attempt']==[0]


def test_actual_runtime_health_gate_detects_observer_loss_without_ros(tmp_path):
    source=ENTRY.read_text();name='center_process_healthy'
    begin=source.index(name+'() {');body=source[begin:source.index('\n}\n',begin)+3]
    sleeper=subprocess.Popen(['sleep','30'])
    try:
        sleeper.terminate();sleeper.wait(timeout=2)
        # A reaped owned PID is known dead; no arbitrary PID is signalled.
        result=subprocess.run(['bash'],input='set -Eeuo pipefail\n'+body+'\ncenter_process_healthy',
            text=True,capture_output=True,timeout=2,
            env={**os.environ,'RUNTIME_STOP_OBSERVER_PID':str(sleeper.pid)})
        assert result.returncode==1 and '观察器已退出' in result.stderr
    finally:
        if sleeper.poll() is None:sleeper.terminate();sleeper.wait(timeout=2)


@pytest.mark.parametrize('observer_enabled',[True,False])
def test_runtime_health_gate_does_not_reject_alive_or_disabled_observer(tmp_path,observer_enabled):
    source=ENTRY.read_text();begin=source.index('center_process_healthy() {')
    body=source[begin:source.index('\n}\n',begin)+3]
    env={**os.environ,'LOG_DIR':str(tmp_path),'P4_OPEN_LOOP':'1','DEPTH_ONLY_TARGET':'0'}
    env.pop('RUNTIME_STOP_OBSERVER_PID',None)
    if observer_enabled:env['RUNTIME_STOP_OBSERVER_PID']=str(os.getpid())
    result=subprocess.run(['bash'],input='set -Eeuo pipefail\n'+body+'\ncenter_process_healthy',
        text=True,capture_output=True,timeout=2,env=env)
    assert result.returncode==0,result.stderr
