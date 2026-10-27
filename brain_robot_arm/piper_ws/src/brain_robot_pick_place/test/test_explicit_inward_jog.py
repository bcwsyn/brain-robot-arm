"""Recorded J5 overrun: explicit inward jog, never implicit snap or wider bounds."""
from types import SimpleNamespace
import pytest
from control_msgs.msg import JointJog
from test_piper_jog_adapter import MODULE, takeover_adapter, cancel_hold


def recorded_adapter(monkeypatch, side=1, residual=.000069776):
    a, emitted = takeover_adapter(monkeypatch)
    a.joint_min[4], a.joint_max[4] = -1.22108, 1.22108
    a.positions['joint5'] = side*(1.22108+residual)
    a._arm(None, SimpleNamespace())
    return a, emitted


def request(a, velocity):
    message = JointJog()
    message.header.stamp.sec = 101
    message.joint_names, message.velocities = ['joint5'], [velocity]
    a._joint_jog(message)


@pytest.mark.parametrize('side', [-1, 1])
def test_recorded_feedback_can_follow_fresh_explicit_inward_jog(monkeypatch, side):
    a, emitted = recorded_adapter(monkeypatch, side)
    before, bounds = dict(a.positions), (list(a.joint_min), list(a.joint_max))
    request(a, -side*.135)
    a._tick()
    actual = emitted[-1].position[4]
    assert a.joint_min[4] <= actual <= a.joint_max[4]
    assert actual == pytest.approx(before['joint5']-side*.135*.02)
    assert abs(actual-before['joint5']) <= a.max_velocity*.02 + 1e-12
    assert a.positions == before and (a.joint_min, a.joint_max) == bounds
    assert emitted[-1].name == a.joint_names  # No gripper command or mode/enable API.


@pytest.mark.parametrize('side', [-1, 1])
@pytest.mark.parametrize('condition', ['outward', 'zero', 'expired', 'stale', 'paused', 'far'])
def test_hold_and_cancellation_do_not_gain_implicit_reentry(monkeypatch, side, condition):
    a, emitted = recorded_adapter(monkeypatch, side, .15 if condition == 'far' else .000069776)
    measured = a.positions['joint5']
    request(a, side*.135 if condition == 'outward' else 0. if condition == 'zero' else -side*.135)
    if condition == 'expired':
        monkeypatch.setattr(MODULE.time, 'monotonic', lambda: 100.5)
    elif condition == 'stale':
        a._state_fresh = lambda: False
    elif condition == 'paused':
        a._trajectory(cancel_hold(102))
    a._tick()
    assert not emitted or emitted[-1].position[4] == measured


def test_helper_without_explicit_motion_permission_keeps_recorded_hold(monkeypatch):
    a, _ = recorded_adapter(monkeypatch)
    measured = a.positions['joint5']
    assert a._limit_visual_target(4, 'joint5', measured-.0027) == measured
