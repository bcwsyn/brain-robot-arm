"""Actual adapter roundoff/Jog handoff in isolated ROS domain 78, no driver/CAN."""
import importlib.util
import os
from pathlib import Path
import threading
import time

import pytest


@pytest.mark.skipif(os.environ.get('PIPER_ADAPTER_ROUNDOFF_DDS_TEST') != '1',
                    reason='explicit isolated DDS test only')
@pytest.mark.parametrize('q5', [(70000 / 1000) * .017444, 1.221149776])
def test_recorded_70_degree_feedback_can_move_inward_after_cancel(q5):
    assert os.environ.get('ROS_DOMAIN_ID') == '78'
    import rclpy
    from control_msgs.msg import JointJog
    from rclpy.executors import SingleThreadedExecutor
    from sensor_msgs.msg import JointState
    from std_srvs.srv import Trigger
    from trajectory_msgs.msg import JointTrajectory

    spec = importlib.util.spec_from_file_location('roundoff_actual_adapter',
        Path(__file__).parents[1] / 'scripts/piper_jog_adapter.py')
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    rclpy.init(args=['--ros-args', '-p', 'motion_enabled:=true', '-p',
                    'joint_max:=[1.5,1.4,0.4,0.8,1.22108,0.8]'])
    adapter = module.PiperJogAdapter()
    witness = rclpy.create_node('isolated_roundoff_witness')
    feedback = witness.create_publisher(JointState, '/joint_states', 10)
    jogs = witness.create_publisher(JointJog, '/servo_node/delta_joint_cmds', 10)
    paths = witness.create_publisher(JointTrajectory, '/brain_robot_grasp/arm_trajectory', 10)
    outputs = []
    witness.create_subscription(JointState, '/joint_commands', outputs.append, 10)
    arm = witness.create_client(Trigger, '/piper_jog_adapter/arm')

    def send_feedback():
        message = JointState()
        message.header.stamp = witness.get_clock().now().to_msg()
        message.name = list(adapter.joint_names) + ['gripper']
        message.position = [0., 0., 0., 0., q5, 0., .099]
        feedback.publish(message)

    feedback_timer = witness.create_timer(.005, send_feedback)
    executor = SingleThreadedExecutor()
    executor.add_node(adapter); executor.add_node(witness)
    thread = threading.Thread(target=executor.spin)
    thread.start()

    def wait_until(predicate, timeout=5):
        deadline = time.monotonic() + timeout
        while not predicate() and time.monotonic() < deadline:
            time.sleep(.01)
        assert predicate()

    try:
        assert arm.wait_for_service(timeout_sec=5)
        wait_until(lambda: len(adapter.positions) >= 6 and adapter._state_fresh())
        assert adapter.joint_max[4] == 1.22108 and q5 > adapter.joint_max[4]
        assert not adapter.armed and not outputs
        future = arm.call_async(Trigger.Request())
        wait_until(future.done)
        assert future.result().success
        wait_until(lambda: paths.get_subscription_count() > 0 and jogs.get_subscription_count() > 0)
        marker = JointTrajectory()
        marker.header.stamp = witness.get_clock().now().to_msg()
        marker.header.frame_id = 'piper_cancel_and_hold'
        marker.joint_names = list(adapter.joint_names)
        paths.publish(marker)
        wait_until(lambda: adapter.command_hold_paused)
        before = len(outputs)
        for _ in range(10):
            jog = JointJog()
            jog.header.stamp = witness.get_clock().now().to_msg()
            jog.joint_names, jog.velocities = ['joint5'], [-.135]
            jogs.publish(jog)
            time.sleep(.03)
        wait_until(lambda: any(m.position[4] < 1.22108 for m in outputs[before:]))
        assert adapter.armed and not adapter.command_hold_paused
        assert adapter.trajectory is None
        assert adapter.positions['joint5'] == q5
        assert adapter.joint_max[4] == 1.22108
        for command in outputs[before:]:
            assert command.name == adapter.joint_names
            assert 1.22108 - .1 <= command.position[4] <= q5
            assert all(command.position[i] == 0. for i in [0, 1, 2, 3, 5])
            if command.position[4] < q5:
                assert command.position[4] <= adapter.joint_max[4]
    finally:
        feedback_timer.cancel()
        executor.shutdown(timeout_sec=2)
        thread.join(timeout=2)
        adapter.destroy_node(); witness.destroy_node()
        rclpy.shutdown()
