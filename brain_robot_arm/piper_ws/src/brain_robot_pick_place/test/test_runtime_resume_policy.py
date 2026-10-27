"""Replay actual stage names against the recovery policy, without ROS/CAN."""
import importlib.util
import os
from pathlib import Path
import pytest

helper=Path(os.environ.get('BRAIN_ROBOT_TEST_RESUME_HELPER',str(Path.home()/'piper_runtime_can_resume.py')))
spec=importlib.util.spec_from_file_location('resume_stage_policy',helper)
policy=importlib.util.module_from_spec(spec)
spec.loader.exec_module(policy)

# First occurrences from the archived successful 12:20 real trial, in order.
# The test simulates a later communication interruption; it does NOT assert
# an actual hardware fault was injected at any of these stages.
REAL_PRE_CLOSE_SEQUENCE=[
    'WAITING_FOR_LEVEL_ALIGN','WAITING_FOR_COARSE_TARGET_TF',
    'DEPTH_GUIDED_COARSE_APPROACH','TERMINAL_CENTER_ACQUISITION_HOLDING',
    'TARGET_DIRECTED_PREGRASP_PLANNING','AUTOMATIC_RGB_PREGRASP',
    'AUTOMATIC_RGB_DESCENT','AUTOMATIC_RGB_CAPTURE_CORRECTION','GRASP_READY',
]

def logs(root,states,event='CAN_FAULT_STOP',confirmed_can=True,with_checkpoint=True):
    (root/'runtime_recovery.journal').write_text(''.join('STATE\t'+s+'\n' for s in states)+event+'\n')
    (root/'can_health.log').write_text('CAN_RX_STALLED_3S: stop outputs\n' if confirmed_can else '')
    if with_checkpoint and any(s in policy.FROZEN_PHASES for s in states):
        # Policy proves private-file identity only. Actual C++ Load separately
        # validates model content/session/geometry before starting a worker.
        path=root/'frozen_model.checkpoint'
        path.write_text('opaque policy-only fixture, not a decoded model\n')
        path.chmod(0o600)

@pytest.mark.parametrize('last',range(len(REAL_PRE_CLOSE_SEQUENCE)))
@pytest.mark.parametrize('stop',['CAN_FAULT_STOP','SOFTWARE_STOP'])
def test_every_real_preclose_prefix_recovers_only_confirmed_can(tmp_path,last,stop):
    logs(tmp_path,REAL_PRE_CLOSE_SEQUENCE[:last+1]+['FAULT_ESTOP'],event=stop)
    result=policy.classify(tmp_path)
    assert result['eligible'],result
    assert result['reason']=='CAN_INTERRUPTION_BEFORE_CLOSE'
    assert result['old_trajectory_replay'] is False
    assert result['frozen_target_restored'] is False  # decision alone is not an actual restore
    expected='frozen_model' if any(s in policy.FROZEN_PHASES for s in REAL_PRE_CLOSE_SEQUENCE[:last+1]) else 'fresh_reacquire'
    assert result['resume_kind']==expected

def test_late_phase_without_checkpoint_never_falls_back_to_new_depth(tmp_path):
    logs(tmp_path,REAL_PRE_CLOSE_SEQUENCE+['FAULT_ESTOP'],with_checkpoint=False)
    result=policy.classify(tmp_path)
    assert not result['eligible']
    assert result['reason']=='FROZEN_CHECKPOINT_MISSING_OR_NOT_PRIVATE_NO_NEW_DEPTH_FALLBACK'

@pytest.mark.parametrize('veto',['CLOSING_GRIPPER','VERIFYING_GRASP_CONTACT','LIFTING',
    'HOLDING','RELEASE_LOWERING','RELEASING','RELEASED','RELEASE_RETREATING',
    'RELEASE_COMPLETE_HOLDING_SAFE_RETREAT','NEW_UNKNOWN_PHASE'])
def test_real_preclose_prefix_cannot_hide_crossed_close_or_unknown_phase(tmp_path,veto):
    logs(tmp_path,REAL_PRE_CLOSE_SEQUENCE+[veto,'FAULT_ESTOP'])
    assert not policy.classify(tmp_path)['eligible']

@pytest.mark.parametrize('stop',['EXTERNAL_STOP','USER_SIGNAL','UNRECOGNIZED_STOP',''])
def test_new_stage_allowlist_never_overrides_operator_or_unproven_stop(tmp_path,stop):
    logs(tmp_path,REAL_PRE_CLOSE_SEQUENCE+['FAULT_ESTOP'],event=stop)
    assert not policy.classify(tmp_path)['eligible']

def test_real_stage_names_without_can_fault_do_not_retry(tmp_path):
    logs(tmp_path,REAL_PRE_CLOSE_SEQUENCE+['FAULT_ESTOP'],confirmed_can=False)
    assert not policy.classify(tmp_path)['eligible']

def test_truncated_close_record_still_vetoes(tmp_path):
    logs(tmp_path,REAL_PRE_CLOSE_SEQUENCE+['FAULT_ESTOP'])
    with (tmp_path/'runtime_recovery.journal').open('a') as stream:
        stream.write('STATE\tCLOS')
    assert not policy.classify(tmp_path)['eligible']

def test_interrupted_original_observation_requires_new_plan_to_original_goal(tmp_path):
    logs(tmp_path,['WAITING_FOR_LEVEL_ALIGN','FAULT_ESTOP'])
    (tmp_path/'visual_stack.log').write_text(
        '[visual_search_controller-7] [INFO] [1] [visual_search_controller]: STATE -> PREPARE (START_AUTHORIZED)\n'
        '[visual_search_controller-7] [INFO] [2] [visual_search_controller]: STATE -> FAULT (EOG_OR_EXTERNAL_EMERGENCY_STOP)\n'
        '[visual_search_controller-7] [INFO] [3] [visual_search_controller]: STATE -> STOPPED (USER_STOP)\n')
    result=policy.classify(tmp_path)
    assert result['eligible'] and result['resume_kind']=='observation_replan'
    assert not result['old_trajectory_replay']

def test_can_loss_during_attitude_search_retains_current_pose_not_observation(tmp_path):
    logs(tmp_path,['WAITING_FOR_LEVEL_ALIGN','DEPTH_GUIDED_COARSE_APPROACH',
                  'COARSE_ATTITUDE_SEARCH_HOLDING','FAULT_ESTOP'])
    result=policy.classify(tmp_path)
    assert result['eligible'] and result['resume_kind']=='fresh_reacquire'

@pytest.mark.parametrize('confirmed,checkpoint,stop,expected',[
    (True,True,'CAN_FAULT_STOP','CAN_INTERRUPTION_BEFORE_CLOSE'),
    (False,True,'CAN_FAULT_STOP','NO_CONFIRMED_CAN_INTERRUPTION'),
    (True,False,'CAN_FAULT_STOP','FROZEN_CHECKPOINT_MISSING_OR_NOT_PRIVATE_NO_NEW_DEPTH_FALLBACK'),
    (True,True,'USER_SIGNAL','EXTERNAL_OR_OPERATOR_STOP'),
    (True,True,'EXTERNAL_STOP','EXTERNAL_OR_OPERATOR_STOP'),
])
def test_travel_review_wait_preserves_original_resume_authority(tmp_path,confirmed,checkpoint,stop,expected):
    logs(tmp_path,['FROZEN_TRAVEL_REVIEW_HOLDING'],confirmed_can=confirmed,
         with_checkpoint=checkpoint,event=stop)
    result=policy.classify(tmp_path)
    assert result['reason']==expected
    assert result['eligible']==(expected=='CAN_INTERRUPTION_BEFORE_CLOSE')
    if result['eligible']:
        assert result['resume_kind']=='frozen_model' and not result['old_trajectory_replay']

def test_travel_review_wait_cannot_hide_preceding_close(tmp_path):
    logs(tmp_path,['CLOSING_GRIPPER','FROZEN_TRAVEL_REVIEW_HOLDING'])
    assert policy.classify(tmp_path)['reason']=='CLOSE_OR_OTHER_NONRECOVERABLE_PHASE_VISITED'

@pytest.mark.parametrize('later', ['SEARCH (OBSERVE_POSE_REACHED)', 'ALIGN (TARGET_ACQUIRED)',
    'SEARCH (CURRENT_POSE_ACCEPTED)'])
def test_observation_complete_or_current_pose_accepted_never_returns_to_observation(tmp_path,later):
    logs(tmp_path,['WAITING_FOR_LEVEL_ALIGN','FAULT_ESTOP'])
    (tmp_path/'visual_stack.log').write_text(
        '[visual_search_controller]: STATE -> PREPARE (START_AUTHORIZED)\n'
        '[visual_search_controller]: STATE -> '+later+'\n')
    assert policy.classify(tmp_path)['resume_kind']=='fresh_reacquire'

@pytest.mark.parametrize('completed,mode', [(False,'0'),(True,'1')])
def test_actual_supervisor_selects_phase_specific_recovery(tmp_path,completed,mode):
    import subprocess
    entry=Path(os.environ.get('BRAIN_ROBOT_TEST_STARTUP_SCRIPT',
        str(Path.home()/'start_brain_robot_cube_real.sh')))
    source=entry.read_text()
    watcher=tmp_path/'watcher'
    watcher.write_text('#!/bin/bash\ntouch "$1"\nsleep 30\n')
    watcher.chmod(0o700)
    body='''
fail() { exit 71; }
cleanup() { :; }
run_cube_attempt() {
  LOG_DIR="$LOG_ROOT/log_$RUNTIME_ATTEMPT"; mkdir -p "$LOG_DIR"
  printf '%s\\n' "$LOG_DIR" > "$RUNTIME_SUPERVISOR_DIR/attempt_${RUNTIME_ATTEMPT}.logdir"
  printf '%s:%s\\n' "$RUNTIME_ATTEMPT" "$RESUME_CURRENT_POSE" >> "$LOG_ROOT/modes"
  if (( RUNTIME_ATTEMPT > 0 )); then exit 0; fi
  printf 'STATE\\tWAITING_FOR_LEVEL_ALIGN\\nSTATE\\tFAULT_ESTOP\\nCAN_FAULT_STOP\\n' > "$LOG_DIR/runtime_recovery.journal"
  echo 'CAN_RX_STALLED_3S:' > "$LOG_DIR/can_health.log"
  echo '[visual_search_controller]: STATE -> PREPARE (START_AUTHORIZED)' > "$LOG_DIR/visual_stack.log"
  if [[ "$COMPLETED" == 1 ]]; then echo '[visual_search_controller]: STATE -> SEARCH (OBSERVE_POSE_REACHED)' >> "$LOG_DIR/visual_stack.log"; fi
  exit 75
}
'''
    for name in ('can_resume_enabled','can_resume_budget_available',
                 'runtime_operator_stop','runtime_supervisor_cleanup','run_runtime_supervisor'):
        begin=source.index(name+'() {')
        body+='\n'+source[begin:source.index('\n}\n',begin)+3]
    result=subprocess.run(['bash','-c','set -Eeuo pipefail\n'+body+'\nrun_runtime_supervisor'],
        env={**os.environ,'LOG_ROOT':str(tmp_path),'RUNTIME_STOP_OBSERVER':str(watcher),
            'RUNTIME_RECOVERY_HELPER':str(helper),'CAN_AUTO_RESUME':'1','CAN_RESUME_MAX':'2',
            'RESUME_CURRENT_POSE':'0','P4_OPEN_LOOP':'0','DEPTH_ONLY_TARGET':'0',
            'STOP_AFTER_TARGET_ACQUIRED':'0','STARTUP_CHECK_ONLY':'0','COMPLETED':str(int(completed))},
        capture_output=True,text=True,timeout=10)
    assert result.returncode==0,result.stderr+result.stdout
    assert (tmp_path/'modes').read_text().splitlines()==['0:0','1:'+mode]


@pytest.mark.parametrize('receipt', ['CAN_FAULT_STOP', 'SOFTWARE_STOP'])
def test_explicit_delivery_failure_vetoes_even_a_late_executor_receipt(tmp_path, receipt):
    logs(tmp_path, ['DEPTH_GUIDED_COARSE_APPROACH'], event=receipt)
    with (tmp_path/'can_health.log').open('a') as f:
        f.write('CAN_STOP_NOT_ACKNOWLEDGED: stop anyway; automatic resume remains forbidden\n')
    result = policy.classify(tmp_path)
    assert result['eligible'] is False
    assert result['reason'] == 'STOP_DELIVERY_EXPLICITLY_NOT_ACKNOWLEDGED'
