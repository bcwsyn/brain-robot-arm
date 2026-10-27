"""Synthetic ROS services ONLY in explicit domain78; no robot/driver/adapter."""
import copy
import importlib.util
import os
from pathlib import Path
import threading
import time

import pytest

pytestmark=pytest.mark.skipif(os.environ.get('ROS_DOMAIN_ID')!='78',
                            reason='Synthetic scene services require isolated domain78')


@pytest.mark.parametrize('scenario',['slow_read','slow_apply_ack','slow_fk','wrong_geometry','changed_acm'])
def test_original_scene_installer_against_delayed_real_ros_services(scenario):
    import rclpy
    from rclpy.context import Context
    from rclpy.executors import MultiThreadedExecutor
    from rclpy.callback_groups import ReentrantCallbackGroup
    from moveit_msgs.msg import PlanningScene
    from moveit_msgs.srv import ApplyPlanningScene,GetPlanningScene,GetPositionFK
    from geometry_msgs.msg import PoseStamped

    source=Path(__file__).parents[1]/'scripts/apply_support_scene.py'
    spec=importlib.util.spec_from_file_location('isolated_scene_installer',source)
    module=importlib.util.module_from_spec(spec);spec.loader.exec_module(module)
    boxes=[dict(id='piper_support_fixture',center_m=[.4,0.,-.05],dimensions_m=[.6,.5,.1],
                quaternion_xyzw=[0.,0.,0.,1.])]
    expected=module.collision_objects(boxes)
    scene=PlanningScene();counts={'get':0,'apply':0,'fk':0};lock=threading.Lock()
    if scenario=='wrong_geometry':
        scene.world.collision_objects=copy.deepcopy(expected)
        scene.world.collision_objects[0].primitive_poses[0].position.z+=.01
    context=Context();rclpy.init(context=context)
    node=rclpy.create_node('synthetic_support_scene_service_fixture',context=context)
    group=ReentrantCallbackGroup()

    def get(request,response):
        with lock:
            counts['get']+=1;index=counts['get'];snapshot=copy.deepcopy(scene)
        if scenario=='slow_read' and index==1:time.sleep(.20)
        response.scene=snapshot;return response

    def apply(request,response):
        with lock:
            counts['apply']+=1
            scene.world.collision_objects=copy.deepcopy(request.scene.world.collision_objects)
            if scenario=='slow_fk':
                for item in scene.world.collision_objects:item.header.frame_id='world'
            if scenario=='changed_acm':scene.allowed_collision_matrix.entry_names=['changed_fixture']
        if scenario=='slow_apply_ack':time.sleep(.25)
        response.success=True;return response

    def fk(request,response):
        with lock:counts['fk']+=1;index=counts['fk']
        if scenario=='slow_fk' and index==1:time.sleep(.20)
        response.error_code.val=1;response.fk_link_names=['base_link']
        pose=PoseStamped();pose.header.frame_id=request.header.frame_id;pose.pose.orientation.w=1.
        response.pose_stamped=[pose];return response

    services=[node.create_service(kind,name,callback,callback_group=group) for kind,name,callback in (
        (ApplyPlanningScene,'/apply_planning_scene',apply),
        (GetPlanningScene,'/get_planning_scene',get),
        (GetPositionFK,'/compute_fk',fk))]
    executor=MultiThreadedExecutor(num_threads=4,context=context);executor.add_node(node)
    thread=threading.Thread(target=executor.spin);thread.start()
    try:
        if scenario in ('wrong_geometry','changed_acm'):
            with pytest.raises(RuntimeError,match='Conflicting|Collision exemptions'):
                module.install_and_verify(boxes,.06,wait_until_ready=True)
        else:
            result=module.install_and_verify(boxes,.06,wait_until_ready=True)
            assert result['geometry_readback_matches'] and result['allowed_collision_matrix_unchanged']
            assert result['wait_until_ready'] and counts['apply']==1
            if scenario=='slow_apply_ack':assert result['apply_confirmed_by_readback_without_ack']
            if scenario=='slow_read':assert counts['get']>=3
            if scenario=='slow_fk':assert counts['fk']>=2
    finally:
        executor.shutdown();thread.join(timeout=2);node.destroy_node()
        rclpy.shutdown(context=context)
        assert not thread.is_alive()
