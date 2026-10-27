"""Deterministic publication stalls; fake clock/message sinks, no node or CAN."""
import random
from types import SimpleNamespace

import pytest

from test_piper_jog_adapter import MODULE, progress_adapter


def timed_adapter(monkeypatch, mode='trajectory'):
    adapter, _ = progress_adapter(monkeypatch, .3)
    clock, sent = [100.02], []
    monkeypatch.setattr(MODULE.time, 'monotonic', lambda: clock[0])
    if mode == 'jog':
        adapter.trajectory = None
        adapter.velocities['joint4'] = adapter.max_velocity
        adapter.last_command_time = clock[0]
    return adapter, clock, sent


@pytest.mark.parametrize('mode', ['trajectory', 'jog'])
@pytest.mark.parametrize('publish_delay', [.03, .20])
def test_delayed_publish_does_not_give_next_tick_a_catchup_budget(
        monkeypatch, mode, publish_delay):
    adapter, clock, sent = timed_adapter(monkeypatch, mode)

    def publish(message):
        if not sent:
            clock[0] += publish_delay
        sent.append((clock[0], list(message.position)))

    adapter.command_publisher = SimpleNamespace(publish=publish)
    adapter._tick()
    assert len(sent) == 1
    clock[0] += .001
    adapter.last_state_time = adapter.last_command_time = clock[0]
    adapter._tick()
    assert len(sent) == 2  # Resumes on path, not an indefinite rejection loop.
    interval = sent[1][0]-sent[0][0]
    step = max(abs(a-b) for a, b in zip(sent[1][1], sent[0][1]))
    assert step <= adapter.max_velocity*interval+1e-12
    assert adapter._last_published_at == clock[0]


def test_feedback_expiring_inside_tick_cannot_publish_or_commit_or_consume_gripper(
        monkeypatch):
    adapter, clock, sent = timed_adapter(monkeypatch)
    adapter.last_state_time = clock[0]
    adapter.pending_gripper_target, adapter.pending_gripper_frames = .05, 3
    apply = adapter._apply_trajectory

    def delayed_apply(now, dt):
        result = apply(now, dt)
        clock[0] += .21
        return result

    adapter._apply_trajectory = delayed_apply
    adapter.command_publisher = SimpleNamespace(publish=sent.append)
    before = dict(adapter.targets)
    adapter._tick()
    assert not sent
    assert adapter.targets == before
    assert adapter._checked_cursor.current() == (0.,)*6
    assert adapter.pending_gripper_frames == 3
    assert adapter.armed  # Existing hard timeout, not a new disarm boundary.


@pytest.mark.parametrize('seed', range(10))
def test_mixed_tick_and_publisher_delays_keep_completion_based_step_bound(
        monkeypatch, seed):
    adapter, clock, sent = timed_adapter(monkeypatch)
    rng = random.Random(seed)

    def publish(message):
        clock[0] += rng.choice([0., .005, .07, .18])
        sent.append((clock[0], list(message.position)))

    adapter.command_publisher = SimpleNamespace(publish=publish)
    for _ in range(180):
        if sent:
            adapter.positions.update(zip(adapter.joint_names, sent[-1][1]))
        clock[0] += rng.choice([.001, .002, .02, .06])
        adapter.last_state_time = clock[0]
        adapter._tick()
    assert len(sent) > 100
    for (t0, q0), (t1, q1) in zip(sent, sent[1:]):
        assert max(abs(b-a) for a, b in zip(q0, q1)) <= (
            adapter.max_velocity*min(t1-t0, .10)+1e-12)
        assert all(abs(q) < 1e-12 for i, q in enumerate(q1) if i != 3)
        assert q0[3] <= q1[3]+1e-12  # Same checked line; no backward reset.
