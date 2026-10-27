"""Local plugin lifetime configuration only; no ROS/hardware startup."""
import ast
import hashlib
import io
from pathlib import Path
from types import SimpleNamespace

import pytest

LAUNCH = Path(__file__).resolve().parents[2]/'brain_robot_ball_pick/launch/cube_visual_search.launch.py'
PLUGINS = {
    '/opt/ros/humble/lib/libmoveit_move_group_default_capabilities.so.2.5.9':
        ('caps', '7b6f41c43a079b13ef137033f6a83db97e11629dac661903caf28bde1179542d'),
    '/opt/ros/humble/lib/libmoveit_simple_controller_manager.so.2.5.9':
        ('ctrl', '4ca0c0f5b92868b5746ce5e95661d83f2af22a6bbe6cddcd114c6cc7a6c0e80b'),
}


def helper(opener=open, hashing=hashlib):
    node, = [n for n in ast.parse(LAUNCH.read_text()).body
             if isinstance(n, ast.FunctionDef) and n.name == '_move_group_plugin_lifetime_environment']
    namespace = {'open': opener, 'hashlib': hashing}
    exec(compile(ast.Module(body=[node], type_ignores=[]), str(LAUNCH), 'exec'), namespace)
    return namespace[node.name]


def test_actual_installed_plugin_pair_matches_recorded_identity():
    # Real input hashes, not mocked success. Only reads existing library bytes.
    env = helper()()
    assert env == {'LD_PRELOAD': ':'.join(PLUGINS)}


@pytest.mark.parametrize('bad_path', list(PLUGINS))
def test_changed_plugin_fails_before_launch(bad_path):
    def opener(path, mode):
        assert mode == 'rb' and path in PLUGINS
        return io.BytesIO(b'changed' if path == bad_path else PLUGINS[path][0].encode())
    digests = {tag.encode(): expected for tag, expected in PLUGINS.values()}
    hashing = SimpleNamespace(sha256=lambda data: SimpleNamespace(
        hexdigest=lambda: digests.get(data, hashlib.sha256(data).hexdigest())))
    with pytest.raises(RuntimeError, match='MoveIt plugin version changed'):
        helper(opener, hashing)()


def test_missing_plugin_never_falls_back_to_unverified_libraries():
    def missing(*_):
        raise FileNotFoundError('isolated missing-plugin fixture')
    with pytest.raises(FileNotFoundError):
        helper(missing)()


def test_environment_is_scoped_only_to_move_group():
    nodes = [n for n in ast.walk(ast.parse(LAUNCH.read_text())) if isinstance(n, ast.Call)
             and isinstance(n.func, ast.Name) and n.func.id == 'Node']
    selected = []
    for node in nodes:
        kw = {k.arg: k.value for k in node.keywords}
        env = kw.get('additional_env')
        if isinstance(env, ast.Call) and isinstance(env.func, ast.Name) and env.func.id == '_move_group_plugin_lifetime_environment':
            selected.append(ast.literal_eval(kw['name']))
    assert selected == ['move_group']
    assert 'export LD_PRELOAD' not in (Path.home()/'start_brain_robot_cube_real.sh').read_text()


def test_trajectory_execution_remains_disabled():
    tree = ast.parse(LAUNCH.read_text())
    pairs = [(k.value, v.value) for n in ast.walk(tree) if isinstance(n, ast.Dict)
             for k, v in zip(n.keys, n.values)
             if isinstance(k, ast.Constant) and isinstance(v, ast.Constant)]
    assert ('allow_trajectory_execution', False) in pairs
    assert ('motion_enabled', False) in pairs
