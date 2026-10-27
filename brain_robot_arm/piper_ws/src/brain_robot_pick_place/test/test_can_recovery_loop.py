"""Actual recovery wait/cancel helpers with synthetic link attempts, no ROS/CAN."""
import os
from pathlib import Path
import signal
import subprocess
import time

import pytest

SOURCE=Path(os.environ.get('BRAIN_ROBOT_TEST_STARTUP_SCRIPT',
    str(Path.home()/'start_brain_robot_cube_real.sh')))


def function(name):
    source=SOURCE.read_text();begin=source.index(name+'() {')
    return source[begin:source.index('\n}\n',begin)+3]


def recovery_script(fast=True):
    body='set -Eeuo pipefail\n'+'\n'.join(function(name) for name in (
        'can_resume_enabled','can_recovery_wait_allowed',
        'stop_can_recovery_worker','recover_can_before_motion'))
    body+=r'''
fail() { echo "$*" >&2; exit 71; }
visual_stack_processes_exist() { [[ "$CONTROL_ALIVE" == 1 ]]; }
pgrep() { return 1; }
record_verified_can_echo_baseline() {
  [[ "$CAN_ECHO_BASELINE_COUNT" == 7 && "$CAN_ECHO_BASELINE_RECORD" == "$EXPECTED_BASELINE" ]]
}
recover_can_before_motion_once() {
  echo "$BASHPID" > "$LOG_DIR/helper.pid"
  local number=0
  [[ ! -f "$LOG_DIR/number" ]] || number=$(<"$LOG_DIR/number")
  ((number += 1)); echo "$number" > "$LOG_DIR/number"
  if [[ "$BLOCK_WORKER" == 1 ]]; then sleep 1; exit 1; fi
  if (( number <= FAILURES )); then exit "${HELPER_EXIT:-1}"; fi
  printf '%s\n' "$EXPECTED_BASELINE" > "$LOG_DIR/can0_echo.baseline"
}
trap stop_can_recovery_worker EXIT
trap 'exit 130' INT TERM
recover_can_before_motion
printf '%s\n' "$CAN_ECHO_BASELINE_RECORD"
'''
    if fast:
        body+='\n'
        # Accelerate sleeps only, retaining the actual loop and cancellation checks.
        body=body.replace('trap stop_can_recovery_worker EXIT',
            'sleep() { command sleep .001; }\ntrap stop_can_recovery_worker EXIT')
    return body


@pytest.fixture
def rig(tmp_path):
    baseline='v1 test-original-epoch 7 '+'a'*64
    return tmp_path,{**os.environ,'LOG_DIR':str(tmp_path),'CAN_RESUME_MAX':'unlimited',
        'MOTION_ARMED':'0','CAN_STARTUP_RECOVERY_ATTEMPTED':'0','CAN_RECOVERY_PID':'',
        'CONTROL_ALIVE':'0','BLOCK_WORKER':'0','FAILURES':'4',
        'EXPECTED_BASELINE':baseline,'BRAIN_ROBOT_FROZEN_RESUME_VETO':str(tmp_path/'veto')}


def test_four_failed_bounded_attempts_then_accept_original_epoch(rig):
    root,env=rig
    result=subprocess.run(['bash','-c',recovery_script()],env=env,
        capture_output=True,text=True,timeout=8)
    assert result.returncode==0,result.stdout+result.stderr
    assert (root/'number').read_text().strip()=='5'
    logs=(root/'can_recovery.log').read_text()
    for cycle,delay in enumerate([1,2,4,8],1):
        assert f'RECOVERY_CYCLE_FAILED cycle={cycle} status=1 backoff_s={delay}' in logs
    assert 'RECOVERY_CYCLE_ACCEPTED cycle=5' in logs
    assert result.stdout.rstrip().endswith(env['EXPECTED_BASELINE'])


def test_backoff_is_capped_without_capping_total_cycles(rig):
    root,env=rig
    result=subprocess.run(['bash','-c',recovery_script()],env={**env,'FAILURES':'8'},
        capture_output=True,text=True,timeout=10)
    assert result.returncode==0,result.stderr
    assert (root/'number').read_text().strip()=='9'
    logs=(root/'can_recovery.log').read_text()
    assert 'cycle=6 status=1 backoff_s=30' in logs
    assert 'cycle=8 status=1 backoff_s=30' in logs
    assert 'backoff_s=60' not in logs


def test_retry_disabled_keeps_single_bounded_attempt(rig):
    root,env=rig
    result=subprocess.run(['bash','-c',recovery_script()],env={**env,'CAN_RESUME_MAX':'0'},
        capture_output=True,text=True,timeout=3)
    assert result.returncode!=0 and (root/'number').read_text().strip()=='1'


@pytest.mark.parametrize('status', ['75','130','137','139'])
def test_abnormal_recovery_helper_exit_is_not_an_interface_retry(rig,status):
    root,env=rig
    result=subprocess.run(['bash','-c',recovery_script()],env={**env,'HELPER_EXIT':status},
        capture_output=True,text=True,timeout=3)
    assert result.returncode!=0 and (root/'number').read_text().strip()=='1'


@pytest.mark.parametrize('guard', ['armed','control','already_attempted','veto','observer'])
def test_original_output_stop_and_veto_guards_precede_any_recovery(rig,guard):
    root,env=rig
    if guard=='armed':env['MOTION_ARMED']='1'
    if guard=='control':env['CONTROL_ALIVE']='1'
    if guard=='already_attempted':env['CAN_STARTUP_RECOVERY_ATTEMPTED']='1'
    if guard=='veto':(root/'veto').write_text('{}')
    if guard=='observer':
        process=subprocess.Popen(['true']);process.wait()
        env['RUNTIME_STOP_OBSERVER_PID']=str(process.pid)
    result=subprocess.run(['bash','-c',recovery_script()],env=env,
        capture_output=True,text=True,timeout=3)
    assert result.returncode!=0 and not (root/'number').exists()


@pytest.mark.parametrize('when', ['worker','backoff'])
@pytest.mark.parametrize('stop', ['signal','veto'])
def test_stop_during_worker_or_backoff_never_starts_another_attempt(rig,when,stop):
    root,env=rig
    if when=='worker':env['BLOCK_WORKER']='1'
    with (root/'output').open('w') as output:
        process=subprocess.Popen(['bash','-c',recovery_script(fast=False)],env=env,
            stdout=output,stderr=subprocess.STDOUT)
        try:
            deadline=time.monotonic()+3
            while True:
                ready=(root/'helper.pid').exists() if when=='worker' else (
                    (root/'can_recovery.log').exists() and
                    'RECOVERY_CYCLE_FAILED' in (root/'can_recovery.log').read_text())
                if ready:break
                assert process.poll() is None
                assert time.monotonic()<deadline
                time.sleep(.01)
            if stop=='signal':process.send_signal(signal.SIGTERM)
            else:(root/'veto').write_text('{}')
            assert process.wait(timeout=3)!=0
        finally:
            if process.poll() is None:process.terminate();process.wait(timeout=3)
    assert (root/'number').read_text().strip()=='1'
    worker_pid=int((root/'helper.pid').read_text())
    assert not Path(f'/proc/{worker_pid}').exists()


def test_bounded_link_sequence_remains_original_and_command_free_of_robot_actions():
    body=function('recover_can_before_motion_once')
    assert 'configure_can_link_once' in body
    assert 'accept_can_recovery_feedback' in body
    assert body.count('/sys/bus/usb/drivers/gs_usb/unbind')==1
    assert body.count('/sys/bus/usb/drivers/gs_usb/bind')==1
    assert 'timeout -k 2s 5s sudo -n tee' in body
    assert 'SECONDS + 8' in body
    for command in ('ros2','DisableArm','EnableArm','JointCtrl','GripperCtrl'):
        assert command not in body
    assert 'CAN_RESUME_MAX="${BRAIN_ROBOT_CAN_RESUME_MAX:-unlimited}"' in SOURCE.read_text()
