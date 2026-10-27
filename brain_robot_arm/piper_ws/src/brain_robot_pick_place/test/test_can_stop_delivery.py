"""Exercise extracted production stop helpers; fake ROS only, no CAN or motion."""
import os
from pathlib import Path
import signal
import shlex
import subprocess
import time

import pytest

SOURCE = Path(os.environ.get("BRAIN_ROBOT_TEST_STARTUP_SCRIPT",
    str(Path.home() / "start_brain_robot_cube_real.sh")))


def function(name):
    source = SOURCE.read_text()
    begin = source.index(name + "() {")
    return source[begin:source.index("\n}\n", begin) + 3]


def helpers(short=True):
    code = '\n'.join(function(name) for name in (
        'can_resume_enabled', 'stop_can_recovery_worker', 'stop_motion_handshake_worker',
        'can_stop_acknowledged', 'stop_owned_can_stop_publisher',
        'notify_can_fault_stop_and_wait_for_ack'))
    if short:
        code = code.replace('SECONDS + 8', 'SECONDS + 2').replace(
            'timeout -k 1s 9s', 'timeout -k .2s 2.5s')
    return code


@pytest.fixture
def rig(tmp_path):
    logs = tmp_path / 'logs with spaces'
    logs.mkdir()
    (logs / 'runtime_recovery.journal').write_text('STATE\tAUTOMATIC_RGB_PREGRASP\n')
    fake = tmp_path / 'ros2'
    fake.write_text('''#!/bin/bash
echo "$$" > "$LOG_DIR/publisher.pid"
printf '%s\\n' "$*" > "$LOG_DIR/publisher.args"
if [[ "$MODE" == early_exit ]]; then exit 0; fi
if [[ "$MODE" == ignore_term ]]; then trap '' TERM; fi
if [[ "$MODE" == ack || "$MODE" == wrong ]]; then
  sleep .15
  if [[ "$MODE" == ack ]]; then record=CAN_FAULT_STOP; else record=NOT_CAN_FAULT_STOP; fi
  printf '%s\\n' "$record" >> "$LOG_DIR/runtime_recovery.journal"
fi
while :; do sleep .02; done
''')
    fake.chmod(0o700)
    return {**os.environ, 'PATH':str(tmp_path)+':'+os.environ['PATH'],
            'LOG_DIR':str(logs), 'MODE':'ack'}


def command():
    return ('set -Eeuo pipefail\n'+helpers()+'''
CAN_STOP_PUBLISHER_PID=""
trap 'stop_owned_can_stop_publisher' EXIT
trap 'exit 0' INT TERM
notify_can_fault_stop_and_wait_for_ack
''')


def assert_publisher_dead(rig):
    pid = int((Path(rig['LOG_DIR'])/'publisher.pid').read_text())
    # A killed child can briefly be a zombie until its system parent reaps it.
    stat = Path('/proc')/str(pid)/'stat'
    assert not stat.exists() or stat.read_text().split(') ')[1].startswith('Z ')


@pytest.mark.parametrize('mode,ack', [('ack', True), ('wrong', False),
    ('early_exit', False), ('missing', False), ('ignore_term', False)])
def test_real_receipt_required_and_owned_publisher_reaped(rig, mode, ack):
    rig['MODE'] = mode
    begin = time.monotonic()
    result = subprocess.run(['bash', '-c', command()], env=rig,
        capture_output=True, text=True, timeout=5)
    assert result.returncode == (0 if ack else 1), result.stderr
    assert time.monotonic()-begin < 4
    assert ('CAN_STOP_ACKNOWLEDGED:' in result.stdout) == ack
    assert_publisher_dead(rig)
    args = (Path(rig['LOG_DIR'])/'publisher.args').read_text()
    assert '--rate 10 --wait-matching-subscriptions 1' in args
    assert '--qos-durability volatile --qos-reliability reliable' in args
    assert '/brain_robot_control/can_fault_stop std_msgs/msg/Bool {data: true}' in args
    assert 'emergency_stop' not in args
    journal = (Path(rig['LOG_DIR'])/'runtime_recovery.journal').read_text()
    assert ('\nCAN_FAULT_STOP\n' in journal) == ack


def test_interrupt_reaps_publisher_before_guard_exits(rig):
    rig['MODE'] = 'missing'
    process = subprocess.Popen(['bash', '-c', command()], env=rig,
        stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    deadline = time.monotonic()+2
    while not (Path(rig['LOG_DIR'])/'publisher.pid').exists():
        assert time.monotonic() < deadline
        time.sleep(.02)
    process.send_signal(signal.SIGTERM)
    process.communicate(timeout=3)
    assert_publisher_dead(rig)


@pytest.mark.parametrize('receipt,expected', [
    ('CAN_FAULT_STOP\n', 0), ('SOFTWARE_STOP\n', 0),
    ('NOT_CAN_FAULT_STOP\n', 1), ('CAN_FAULT_STOP_suffix\n', 1), ('', 1)])
def test_ack_is_exact_journal_record(rig, receipt, expected):
    (Path(rig['LOG_DIR'])/'runtime_recovery.journal').write_text(receipt)
    result = subprocess.run(['bash','-c',function('can_stop_acknowledged')+
        '\ncan_stop_acknowledged'],env=rig,timeout=2)
    assert result.returncode == expected


@pytest.mark.parametrize('veto', ['USER_SIGNAL', 'EXTERNAL_STOP', 'veto_file', 'ack', 'guard_exit'])
def test_cleanup_wait_does_not_delay_operator_stop_or_terminal_guard(rig, veto):
    logs = Path(rig['LOG_DIR'])
    if veto in ('USER_SIGNAL','EXTERNAL_STOP'):
        with (logs/'runtime_recovery.journal').open('a') as stream:
            stream.write(veto+'\n')
    if veto == 'veto_file':
        (logs/'veto').write_text('{}')
    if veto == 'ack':
        with (logs/'runtime_recovery.journal').open('a') as stream:
            stream.write('CAN_FAULT_STOP\n')
    script = helpers()+function('wait_for_can_stop_delivery')+'''
CAN_AUTO_RESUME=1; CAN_RESUME_MAX=2; MOTION_ARMED=1; SUCCESSFUL_CYCLE_COMPLETE=0
CAN_HEALTH_PID=$BASHPID
[[ "$MODE" != guard_exit ]] || CAN_HEALTH_PID=99999999
BRAIN_ROBOT_FROZEN_RESUME_VETO="$LOG_DIR/veto"
wait_for_can_stop_delivery
'''
    started = time.monotonic()
    result = subprocess.run(['bash','-c',script],env={**rig,'MODE':veto},timeout=2)
    assert result.returncode == 0
    assert time.monotonic()-started < 1


def test_cleanup_wait_is_bounded_when_ack_missing(rig):
    body = function('wait_for_can_stop_delivery').replace('SECONDS + 12','SECONDS + 2')
    # A nonexistent temporary RX path models an absent CAN interface. Never
    # read or modify the host interface in this test.
    body = body.replace('/sys/class/net/can0/statistics/rx_packets',
        shlex.quote(str(Path(rig['LOG_DIR'])/'no_can_interface')))
    script = helpers()+body+'''
CAN_AUTO_RESUME=1; CAN_RESUME_MAX=2; MOTION_ARMED=1; SUCCESSFUL_CYCLE_COMPLETE=0
CAN_HEALTH_PID=$BASHPID
wait_for_can_stop_delivery
'''
    started = time.monotonic()
    result = subprocess.run(['bash','-c',script],env=rig,timeout=4)
    assert result.returncode == 0
    assert time.monotonic()-started < 3
    assert not (Path(rig['LOG_DIR'])/'publisher.pid').exists()


def test_worker_fault_cleanup_keeps_guard_and_executor_receipt_window(rig):
    """Replay the actual ordering: worker faults before the 3s CAN guard."""
    logs = Path(rig['LOG_DIR'])
    rx = logs/'fake_rx'
    rx.write_text('123\n')
    fake = Path(rig['PATH'].split(':')[0])/'ros2'
    fake.write_text('''#!/bin/bash
if [[ "$1" == service ]]; then
  echo "$*" >> "$LOG_DIR/service_calls"
  exit 0
fi
echo "$$" > "$LOG_DIR/publisher.pid"
sleep .2
printf 'CAN_FAULT_STOP\\n' >> "$LOG_DIR/runtime_recovery.journal"
while :; do sleep .02; done
''')
    script = 'set -Eeuo pipefail\n'+helpers(short=False)+'\n'+'\n'.join(
        function(name) for name in ('wait_for_can_stop_delivery','start_can_health_guard','cleanup'))
    script = script.replace('/sys/class/net/can0/statistics/rx_packets',shlex.quote(str(rx)))
    script += '''
PIDS=(); CAMERA_HEALTH_PID=""; CAN_HEALTH_PID=""; LOG_GUARD_PID=""
CAMERA_STARTED_BY_SCRIPT=0; DISABLE_REQUESTED=0; MOTION_ARMED=1
SUCCESSFUL_CYCLE_COMPLETE=0; PICK_PLACE_COMPLETE=0; P4_GRIPPER_TEST_ONLY=0
CAN_AUTO_RESUME=1; CAN_RESUME_MAX=2; P4_OPEN_LOOP=0
gs_usb_echo_error_count() { echo 0; }
ip() { return 0; }
center_process_healthy() { return 0; }
trap cleanup EXIT
trap ':' USR1
start_can_health_guard
sleep .3
exit 1
'''
    started = time.monotonic()
    result = subprocess.run(['bash','-c',script],env=rig,
        capture_output=True,text=True,timeout=10)
    assert result.returncode == 1, result.stderr
    assert time.monotonic()-started < 8
    assert 'CAN_STOP_ACKNOWLEDGED:' in (logs/'can_health.log').read_text()
    assert 'CAN_FAULT_STOP\n' in (logs/'runtime_recovery.journal').read_text()
    assert '/piper_jog_adapter/disarm' in (logs/'service_calls').read_text()
    assert_publisher_dead(rig)


def test_guard_and_cleanup_keep_stop_before_shutdown_and_all_original_gates():
    guard = function('start_can_health_guard')
    assert 'stagnant >= 3' in guard
    assert 'notify_can_fault_stop_and_wait_for_ack || true' in guard
    assert "trap 'stop_owned_can_stop_publisher' EXIT" in guard
    assert guard.index('notify_can_fault_stop_and_wait_for_ack') < guard.index('kill -USR1')
    cleanup = function('cleanup')
    assert cleanup.index('/piper_jog_adapter/disarm') < cleanup.index('wait_for_can_stop_delivery')
    assert cleanup.index('wait_for_can_stop_delivery') < cleanup.index('kill "$CAN_HEALTH_PID"')
    assert cleanup.index('wait_for_can_stop_delivery') < cleanup.index('kill -TERM -- "-$pid"')
    body = function('notify_can_fault_stop_and_wait_for_ack')
    assert 'SECONDS + 8' in body and 'timeout -k 1s 9s' in body
    assert '>> "$LOG_DIR/runtime_recovery.journal"' not in body
    assert '>>"$LOG_DIR/runtime_recovery.journal"' not in body
    assert 'SECONDS + 12' in function('wait_for_can_stop_delivery')


def test_receipt_does_not_end_cleanup_before_inflight_publisher_is_reaped(rig):
    logs = Path(rig['LOG_DIR'])
    (logs/'can_health.log').write_text('[test] CAN_RX_STALLED_3S: stop outputs\n')
    with (logs/'runtime_recovery.journal').open('a') as f:
        f.write('CAN_FAULT_STOP\n')
    body = function('wait_for_can_stop_delivery').replace(
        '/sys/class/net/can0/statistics/rx_packets', shlex.quote(str(logs/'absent_rx')))
    script = helpers()+body+'''
CAN_AUTO_RESUME=1; CAN_RESUME_MAX=2; MOTION_ARMED=1; SUCCESSFUL_CYCLE_COMPLETE=0
P4_OPEN_LOOP=0; DEPTH_ONLY_TARGET=0; STOP_AFTER_TARGET_ACQUIRED=0
(
  sleep .3
  touch "$LOG_DIR/publisher_reaped"
  echo 'CAN_STOP_ACKNOWLEDGED: executor receipt observed; publisher reaped' >> "$LOG_DIR/can_health.log"
) &
CAN_HEALTH_PID=$!
trap 'kill "$CAN_HEALTH_PID" 2>/dev/null || true; wait "$CAN_HEALTH_PID" 2>/dev/null || true' EXIT
wait_for_can_stop_delivery
test -f "$LOG_DIR/publisher_reaped"
'''
    result = subprocess.run(['bash','-c',script], env=rig,
                            capture_output=True, text=True, timeout=3)
    assert result.returncode == 0, result.stdout+result.stderr


def test_bash_syntax():
    subprocess.run(['bash','-n',str(SOURCE)],check=True,timeout=3)
