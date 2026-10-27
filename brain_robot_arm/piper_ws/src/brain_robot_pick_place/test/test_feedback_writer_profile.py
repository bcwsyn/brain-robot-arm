"""DDS mode/scope invariants; native parsing and actual DDS are separate tests."""
import ast
import os
from pathlib import Path
import xml.etree.ElementTree as ET

BALL = Path(__file__).parents[2] / 'brain_robot_ball_pick'
NS = {'d': 'http://www.eprosima.com/XMLSchemas/fastRTPS_Profiles'}


def test_only_measured_feedback_writer_is_asynchronous_commands_remain_synchronous():
    root = ET.parse(BALL/'config/fastdds_adapter_feedback.xml').getroot()
    publishers = root.findall('.//d:publisher', NS)
    modes = {p.get('profile_name'): p.find('d:qos/d:publishMode/d:kind', NS).text
             for p in publishers}
    assert modes == {'piper_sync_default': 'SYNCHRONOUS',
                     '/piper_moveit_joint_states': 'ASYNCHRONOUS'}
    assert next(p for p in publishers if p.get('is_default_profile') == 'true').get(
        'profile_name') == 'piper_sync_default'
    for p in publishers:
        assert [q.tag.split('}')[-1] for q in p.find('d:qos', NS)] == ['publishMode']
    assert root.find('.//d:useBuiltinTransports', NS).text == 'false'
    assert [e.text for e in root.findall('.//d:transport_descriptor/d:type', NS)] == ['UDPv4']


def test_mode_environment_is_scoped_to_adapter_only_and_keeps_original_rmw_memory_policy():
    tree = ast.parse((BALL/'launch/cube_visual_search.launch.py').read_text())
    helper = next(n for n in tree.body if isinstance(n, ast.FunctionDef) and
                  n.name == '_adapter_feedback_environment')
    ns = {'os': os}
    exec(compile(ast.Module(body=[helper], type_ignores=[]), '<actual-launch-helper>', 'exec'), ns)
    env = ns[helper.name](str(BALL))
    assert env == {'FASTRTPS_DEFAULT_PROFILES_FILE': str(BALL/'config/fastdds_adapter_feedback.xml'),
                   'RMW_FASTRTPS_PUBLICATION_MODE': 'AUTO', 'RMW_FASTRTPS_USE_QOS_FROM_XML': '0'}
    scoped = []
    for call in ast.walk(tree):
        if not isinstance(call, ast.Call) or not isinstance(call.func, ast.Name) or call.func.id != 'Node':
            continue
        kw = {k.arg: k.value for k in call.keywords}
        value = kw.get('additional_env')
        if isinstance(value, ast.Call) and isinstance(value.func, ast.Name) and value.func.id == helper.name:
            assert len(value.args) == 1 and isinstance(value.args[0], ast.Name)
            assert value.args[0].id == 'cube_share'
            scoped.append(ast.literal_eval(kw['executable']))
    assert scoped == ['measured_joint_state_relay', 'piper_jog_adapter.py']


def test_real_launch_has_one_measured_only_writer_and_disables_python_forwarding():
    tree = ast.parse((BALL/'launch/cube_visual_search.launch.py').read_text())
    relay, adapter = [], []
    for call in ast.walk(tree):
        if not isinstance(call, ast.Call) or not isinstance(call.func, ast.Name) or call.func.id != 'Node':
            continue
        kw = {k.arg: k.value for k in call.keywords}
        executable = ast.literal_eval(kw['executable']) if isinstance(kw.get('executable'), ast.Constant) else ''
        if executable not in ('measured_joint_state_relay', 'piper_jog_adapter.py'):
            continue
        params = kw['parameters'].elts
        values = {ast.literal_eval(k): ast.literal_eval(v)
                  for p in params if isinstance(p, ast.Dict)
                  for k, v in zip(p.keys, p.values) if isinstance(v, ast.Constant)}
        (relay if executable == 'measured_joint_state_relay' else adapter).append(values)
    assert len(relay) == len(adapter) == 1
    assert relay[0]['input_topic'] == '/joint_states'
    assert relay[0]['output_topic'] == '/piper_moveit_joint_states'
    assert adapter[0]['joint_state_topic'] == '/joint_states'
    assert adapter[0]['publish_filtered_joint_states'] is False
    assert adapter[0]['motion_enabled'] is False
