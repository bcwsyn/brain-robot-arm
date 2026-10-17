"""Current original model/planner only; no adapter, driver, sensors or task nodes."""
import importlib.util
from launch import LaunchDescription, LaunchService, LaunchContext
from launch_ros.actions import Node
from launch.utilities import perform_substitutions

path = '/home/johnwick/piper_ws/src/brain_robot_ball_pick/launch/cube_visual_search.launch.py'
spec = importlib.util.spec_from_file_location('current_original_launch', path)
module = importlib.util.module_from_spec(spec)
spec.loader.exec_module(module)
selected, names = [], []
for entity in module.generate_launch_description().entities:
    if not isinstance(entity, Node):
        continue
    name = entity.node_executable
    if not isinstance(name, str):
        name = perform_substitutions(LaunchContext(), name)
    if name in {'robot_state_publisher', 'static_transform_publisher', 'move_group'}:
        selected.append(entity)
        names.append(name)
assert names.count('move_group') == 1
print('PLANNING_ONLY_NODES', names, flush=True)
service = LaunchService()
service.include_launch_description(LaunchDescription(selected))
raise SystemExit(service.run())
