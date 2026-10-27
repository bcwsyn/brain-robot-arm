"""Actual command callback, mocked transport only. No ROS/CAN/hardware access."""
import ast
import importlib.util
import math
from pathlib import Path
from types import SimpleNamespace

import pytest

ROOT = Path(__file__).resolve().parents[1]
SOURCE = ROOT/'piper/piper_ctrl_single_node.py'
BEFORE = Path('/home/johnwick/brain_robot_logs/gripper_resume_reuse_20261024.8eSsi5'
              '/before/piper_ctrl_single_node.py')


def callback(text, name):
    cls = next(n for n in ast.parse(text).body if isinstance(n, ast.ClassDef) and n.name == 'PiperRosNode')
    return next(n for n in cls.body if isinstance(n, ast.FunctionDef) and n.name == name)


def handshake_span(text):
    node = callback(text, 'joint_callback')
    lines = text.splitlines(keepends=True)
    start = text.index('                    if self._gripper_clear_pending:',
                       sum(map(len, lines[:node.lineno-1])))
    end = text.index('                    self.get_logger().warning(\n'
                     "                        f'Calling GripperCtrl: angle=", start)
    return start, end


def test_exact_scope_only_first_explicit_gripper_handshake_changed():
    before, after = BEFORE.read_text(), SOURCE.read_text()
    a, b = handshake_span(before)
    c, d = handshake_span(after)
    assert after[:c]+before[a:b]+after[d:] == before
    assert 'bool(sample[4] & 0x40)' in after[c:d]
    assert 'not sample[4] & 0x3F' in after[c:d]
    assert '0 <= time.monotonic()-sample[0] <= .5' in after[c:d]
    assert '0 <= sample[2] <= .103' in after[c:d]


def make_driver(*, p4=True, status=0x40, sample_age=.01, opening=.0985,
                pending=True, enabled=True, feedback=True):
    module = ast.parse(SOURCE.read_text())
    cls = next(n for n in module.body if isinstance(n, ast.ClassDef) and n.name == 'PiperRosNode')
    methods = [n for n in cls.body if isinstance(n, ast.FunctionDef) and n.name in {
        'joint_callback', '_p4_gripper_output_allowed'}]
    fixture = ast.Module(body=[ast.ClassDef(name='Fixture', bases=[], keywords=[],
        body=methods, decorator_list=[])], type_ignores=[])
    spec = importlib.util.spec_from_file_location('actual_command_validation', ROOT/'piper/command_validation.py')
    validation = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(validation)
    namespace = dict(math=math, time=SimpleNamespace(monotonic=lambda: 100.),
        clip=lambda x, lo, hi: max(lo, min(hi, x)),
        ARM_JOINT_NAMES=validation.ARM_JOINT_NAMES,
        validate_absolute_joint_state=validation.validate_absolute_joint_state)
    exec(compile(ast.fix_missing_locations(fixture), str(SOURCE), 'exec'), namespace)
    node = namespace['Fixture']()
    node.p4_gentle_gripper = p4
    node._p4_gripper_sample = (100.-sample_age, None, opening, .01, status)
    node._gripper_clear_pending = pending
    node.gripper_exist = True
    node.gripper_val_mutiple = 1
    node.GetEnableFlag = lambda: enabled
    node._can_feedback_available = lambda: feedback
    node._set_joint_control_mode = lambda speed: None
    node.logs, node.gripper_calls, node.joint_calls = [], [], []
    logger = SimpleNamespace(**{key: node.logs.append for key in ('info', 'warning', 'error')})
    node.get_logger = lambda: logger
    node.piper = SimpleNamespace(GripperCtrl=lambda *args: node.gripper_calls.append(args),
                                JointCtrl=lambda *args: node.joint_calls.append(args))
    node.command = SimpleNamespace(name=list(validation.ARM_JOINT_NAMES)+['gripper'],
        position=[.1,.2,-.3,.4,.5,-.6,.098], velocity=[], effort=[0.]*6+[.5])
    return node


@pytest.mark.parametrize('status', [0x40, 0xC0])
def test_resumed_healthy_enabled_jaw_gets_only_requested_target(status):
    node = make_driver(status=status)
    node.joint_callback(node.command)
    assert node.gripper_calls == [(98000, 500, 0x01, 0)]
    assert not node._gripper_clear_pending
    assert len(node.joint_calls) == 1
    assert any('startup reuse' in line for line in node.logs)
    node.joint_callback(node.command)
    assert node.gripper_calls == [(98000,500,1,0)]*2


def test_arm_service_marking_pending_again_does_not_reset_enabled_jaw():
    node = make_driver()
    for _ in range(3):
        node._gripper_clear_pending = True
        node.joint_callback(node.command)
    assert node.gripper_calls == [(98000,500,1,0)]*3


@pytest.mark.parametrize('status', [1, 2, 4, 8, 16, 32, 0x41, 0xFF])
def test_existing_fault_gate_still_suppresses_all_gripper_output(status):
    node = make_driver(status=status)
    node.joint_callback(node.command)
    assert node.gripper_calls == [] and node._gripper_clear_pending


@pytest.mark.parametrize('kwargs', [dict(sample_age=.501), dict(opening=math.nan),
                                   dict(opening=-.001), dict(opening=.104),
                                   dict(enabled=False), dict(feedback=False)])
def test_existing_freshness_opening_and_global_gates_retained(kwargs):
    node = make_driver(**kwargs)
    node.joint_callback(node.command)
    assert node.gripper_calls == [] and node._gripper_clear_pending


def test_legacy_profile_keeps_original_handshake():
    node = make_driver(p4=False)
    node.joint_callback(node.command)
    assert node.gripper_calls == [(0,500,2,0),(0,500,1,0),(98000,500,1,0)]


def test_not_enabled_but_fault_free_jaw_keeps_original_explicit_enable_path():
    node = make_driver(status=0)
    node.joint_callback(node.command)
    assert node.gripper_calls == [(98500,500,2,0),(98500,500,1,0),(98000,500,1,0)]


def test_six_axis_only_command_still_never_touches_gripper():
    node = make_driver()
    node.command.name.pop()
    node.command.position.pop()
    node.joint_callback(node.command)
    assert node.gripper_calls == [] and node._gripper_clear_pending


def test_rejected_partial_arm_command_has_no_can_output():
    node = make_driver()
    node.command.name.pop(0)
    node.command.position.pop(0)
    node.joint_callback(node.command)
    assert node.gripper_calls == node.joint_calls == []
