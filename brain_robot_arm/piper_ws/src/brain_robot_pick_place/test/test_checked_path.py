import math
import random
import sys
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).parents[1]/'scripts'))
from checked_path import CheckedPath


def test_shared_phase_does_not_clip_axes_into_an_unchecked_point():
    path = CheckedPath([(0., [0., 0.]), (.1, [.08, .01])], .189, .1)
    proposal = path.propose(.02, [0., 0.])
    q = proposal[0]
    assert q == pytest.approx([.00378, .0004725])
    assert q[0]/.08 == pytest.approx(q[1]/.01)


def test_corner_is_emitted_before_any_point_on_the_next_segment():
    path = CheckedPath([(0., [0., 0.]), (.01, [.001, 0.]), (.02, [.001, .001])], .189, .1)
    p = path.propose(.1, [0., 0.])
    assert p[0] == (.001, 0.)
    path.commit(p)
    assert path.propose(.1, p[0])[0] == (.001, .001)


def test_no_proposal_or_uncommitted_proposal_cannot_advance_after_a_feedback_gap():
    path = CheckedPath([(0., [0.]), (.1, [-.3])], .189, .1)
    for _ in range(20):
        path.commit(path.propose(.02, [0.]))
    assert path.current()[0] == pytest.approx(-.0756)
    path.propose(.1, [0.])  # An unaccepted output must not consume path progress.
    assert path.current()[0] == pytest.approx(-.0756)
    # No wall-clock argument exists: ten minutes cannot cause a catch-up jump.
    p = path.propose(.02, [0.])
    assert p[0][0] == pytest.approx(-.07938)


def test_stationary_actual_feedback_caps_lead_without_reverse_anchor_reset():
    path = CheckedPath([(0., [0.]), (.1, [-.3])], .189, .1)
    targets = []
    for _ in range(200):
        p = path.propose(.02, [0.])
        targets.append(p[0][0])
        path.commit(p)
    assert min(targets) == pytest.approx(-.1)
    assert all(b <= a+1e-12 for a, b in zip(targets, targets[1:]))
    assert not path.finished()


def test_incompatible_actual_motion_is_rejected_without_reanchoring():
    path = CheckedPath([(0., [0.]), (.1, [-.3])], .189, .1)
    with pytest.raises(ValueError, match='incompatible'):
        path.propose(.02, [.25])
    assert path.current() == (0.,)


@pytest.mark.parametrize('seed', range(20))
def test_random_six_axis_paths_keep_all_points_on_original_segments(seed):
    rng = random.Random(seed)
    samples = [(0., (0.,)*6)]
    for step in range(1, 16):
        samples.append((step*.1, tuple(q+rng.uniform(-.08, .08) for q in samples[-1][1])))
    path = CheckedPath(samples, .189, .1)
    actual, previous = list(samples[0][1]), samples[0][1]
    for tick in range(10000):
        for i in range(6):
            actual[i] += .15*(previous[i]-actual[i])
        dt = rng.uniform(.001, .1)
        old_segment = path.segment
        p = path.propose(dt, actual)
        q, segment, alpha = p
        assert all(abs(v-u) <= .189*dt+1e-10 for u, v in zip(previous, q))
        assert all(abs(v-m) <= .1+1e-10 for v, m in zip(q, actual))
        if old_segment < len(samples)-1:
            a, b = samples[old_segment][1], samples[old_segment+1][1]
            fractions = [(v-u)/(w-u) for u, w, v in zip(a, b, q) if abs(w-u)>1e-12]
            assert max(fractions)-min(fractions) < 1e-9
            assert all(-1e-10 <= f <= 1.+1e-10 for f in fractions)
        path.commit(p)
        previous = q
        if path.finished():
            assert q == samples[-1][1]
            break
    else:
        pytest.fail('valid path did not complete')
