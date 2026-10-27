"""Only an opt-in relay disables forwarding; raw control feedback is unchanged."""
import os
from pathlib import Path
from sensor_msgs.msg import JointState
from test_piper_jog_adapter import make_adapter


def test_external_relay_keeps_measured_control_state_without_any_feedback_publish(monkeypatch):
    adapter = make_adapter()
    adapter.armed = False
    adapter.filtered_joint_state_publisher = None
    monkeypatch.setattr('piper_jog_adapter.time.monotonic', lambda: 123.)
    measured = JointState()
    measured.header.stamp.sec = 50
    measured.name = [f'joint{i}' for i in range(1, 7)] + ['gripper']
    measured.position = [.1, .2, -.3, .4, .5, -.6, .099]
    adapter._joint_state(measured)
    assert adapter.positions == dict(zip(measured.name[:6], measured.position[:6]))
    assert adapter.targets == adapter.positions
    assert adapter.last_state_time == 123.
    assert measured.header.stamp.sec == 50
    assert adapter.filtered_joint_state_publisher is None


def test_external_relay_does_not_follow_actual_into_command_target_when_armed(monkeypatch):
    adapter = make_adapter()
    adapter.armed = True
    adapter.filtered_joint_state_publisher = None
    before = dict(adapter.targets)
    measured = JointState()
    measured.name = [f'joint{i}' for i in range(1, 7)] + ['gripper']
    measured.position = [.01]*6 + [.099]
    adapter._joint_state(measured)
    assert adapter.targets == before
    assert adapter.positions['joint1'] == .01


def test_original_entry_requires_checks_and_cleans_new_relay():
    path = Path(os.environ.get('PIPER_ENTRY_UNDER_TEST',
                               str(Path.home()/'start_brain_robot_cube_real.sh')))
    entry = path.read_text()
    def function(name):
        return entry.split(name+'() {', 1)[1].split('\n}', 1)[0]
    for name in ('center_process_healthy', 'visual_stack_processes_exist', 'stop_stale_visual_stack'):
        assert 'measured_joint_state_relay' in function(name)
    assert '--node /measured_joint_state_relay' in function('run_cube_attempt')
    assert 'BRAIN_ROBOT_STARTUP_CHECK_ONLY' in entry
