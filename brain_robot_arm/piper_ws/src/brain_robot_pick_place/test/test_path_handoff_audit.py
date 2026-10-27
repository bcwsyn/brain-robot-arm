from types import SimpleNamespace

import pytest
from builtin_interfaces.msg import Time

from test_piper_jog_adapter import MODULE, progress_adapter, progress_tick, make_trajectory


def test_rejected_v1_counterexample_waits_then_emits_only_new_path_points():
    # Pure method helpers use pytest's monkeypatch, never a ROS node or CAN.
    with pytest.MonkeyPatch.context() as patch:
        adapter, emitted = progress_adapter(patch, -.3)
        for step in range(1, 6):
            progress_tick(adapter, patch, 100.+step*.02)
        previous = emitted[-1].position[3]
        assert previous == pytest.approx(-.0189)
        goal = [0.]*6
        goal[3] = .05
        adapter._trajectory(make_trajectory([(0., [0.]*6), (.1, goal)]))
        count = len(emitted)
        progress_tick(adapter, patch, 100.12)
        assert len(emitted)==count  # No negative off-path smoothing point.
        for step in range(2, 40):
            progress_tick(adapter, patch, 100.1+step*.02)
        assert len(emitted)>count
        assert all(0. <= m.position[3] <= .05 for m in emitted[count:])
        assert emitted[count].position[3] == 0.  # Original checked start, not a made-up bridge.


def test_pause_receipt_records_last_sent_target_not_old_actual():
    with pytest.MonkeyPatch.context() as patch:
        adapter, emitted = progress_adapter(patch, -.3)
        for step in range(1, 21):
            progress_tick(adapter, patch, 100.+step*.02)
        expected = list(emitted[-1].position)
        adapter.get_clock = lambda: SimpleNamespace(now=lambda: SimpleNamespace(
            to_msg=lambda: Time(sec=200, nanosec=0)))
        reply = adapter._pause_for_observation(None, SimpleNamespace())
        fields = reply.message.split()
        assert reply.success
        assert fields[:2] == ['CANCELLED_NO_OUTPUT_V1', '6']
        assert [float(v) for v in fields[2:]] == expected
        assert adapter.positions['joint4'] == 0. and expected[3] == pytest.approx(-.0756)
        count = len(emitted)
        for step in range(1, 50):
            progress_tick(adapter, patch, 100.4+step*.02)
        assert len(emitted)==count


def test_same_node_rearm_discards_path_but_cannot_reset_wire_continuity():
    with pytest.MonkeyPatch.context() as patch:
        adapter, emitted = progress_adapter(patch, -.3)
        for step in range(1, 21):
            progress_tick(adapter, patch, 100.+step*.02)
        previous = list(emitted[-1].position)
        count = len(emitted)
        reply = adapter._arm(None, SimpleNamespace())
        assert reply.success and adapter.trajectory is None
        progress_tick(adapter, patch, 100.42)
        assert len(emitted)==count
        adapter.positions.update(dict(zip(adapter.joint_names,previous)))
        goal = list(previous)
        goal[3] = .05
        adapter._trajectory(make_trajectory([(0.,previous),(1.,goal)]))
        progress_tick(adapter, patch, 100.44)
        assert len(emitted)==count+1
        assert previous[3] < emitted[-1].position[3] <= previous[3]+.189*.02+1e-12


def test_idle_holds_final_checked_target_instead_of_following_downward_feedback():
    with pytest.MonkeyPatch.context() as patch:
        adapter, emitted = progress_adapter(patch, -.074293996)
        for step in range(1, 100):
            if emitted:
                adapter.positions['joint4'] += .5*(emitted[-1].position[3]-adapter.positions['joint4'])
            progress_tick(adapter, patch, 100.+step*.02)
            if adapter.trajectory is None:
                break
        assert adapter.trajectory is None
        goal = emitted[-1].position[3]
        adapter.positions['joint4'] = goal+.002
        for step in range(1, 30):
            progress_tick(adapter, patch, 103.+step*.02)
            assert emitted[-1].position[3] == goal
        before = len(emitted)
        adapter.positions['joint4'] = goal+.1001
        progress_tick(adapter, patch, 104.)
        assert not adapter.armed and len(emitted)==before


@pytest.mark.parametrize('joint_index', range(6))
@pytest.mark.parametrize('side', [-1, 1])
@pytest.mark.parametrize('velocity', [0., -.189, .189])
def test_idle_or_blocked_outward_jog_does_not_reanchor_an_existing_limit_hold(
        monkeypatch, joint_index, side, velocity):
    from test_piper_jog_adapter import takeover_adapter
    adapter, emitted = takeover_adapter(monkeypatch)
    name = adapter.joint_names[joint_index]
    boundary = adapter.joint_min[joint_index] if side<0 else adapter.joint_max[joint_index]
    adapter.positions[name] = boundary
    adapter._arm(None, SimpleNamespace())
    progress_tick(adapter, monkeypatch, 100.02)
    assert emitted[-1].position[joint_index] == boundary
    adapter.positions[name] = boundary+side*.001
    adapter.velocities[name] = velocity
    adapter.last_command_time = 100.04
    progress_tick(adapter, monkeypatch, 100.04)
    if velocity*side >= 0.:
        assert emitted[-1].position[joint_index] == boundary
    else:
        assert side*(emitted[-1].position[joint_index]-boundary) <= 0.
    assert adapter.armed
