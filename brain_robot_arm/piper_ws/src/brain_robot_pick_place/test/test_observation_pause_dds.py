"""Actual adapter pause service, isolated ROS domain only; no CAN/robot."""
import importlib.util
import os
from pathlib import Path
import threading
import time

import pytest


@pytest.mark.skipif(os.environ.get('PIPER_OBSERVATION_PAUSE_DDS_TEST') != '1',
                    reason='explicit isolated DDS test only')
def test_pause_ack_stops_old_path_without_disarming_and_requires_new_path():
    assert os.environ.get('ROS_DOMAIN_ID') == '78'
    import rclpy
    from rclpy.executors import SingleThreadedExecutor
    from sensor_msgs.msg import JointState
    from std_srvs.srv import Trigger
    from trajectory_msgs.msg import JointTrajectory, JointTrajectoryPoint

    source = Path(__file__).parents[1] / 'scripts/piper_jog_adapter.py'
    spec = importlib.util.spec_from_file_location('actual_pause_adapter', source)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    rclpy.init(args=[])
    adapter = module.PiperJogAdapter()
    witness = rclpy.create_node('isolated_observation_pause_witness')
    feedback = witness.create_publisher(JointState, '/joint_states', 10)
    commands = []
    witness.create_subscription(JointState, '/joint_commands', commands.append, 10)
    client = witness.create_client(Trigger, '/piper_jog_adapter/pause_for_observation')
    trajectories = witness.create_publisher(JointTrajectory, '/brain_robot_grasp/arm_trajectory', 10)

    def send_feedback():
        message = JointState()
        message.header.stamp = witness.get_clock().now().to_msg()
        message.name = [f'joint{i}' for i in range(1,7)] + ['gripper']
        message.position = [0.]*6 + [.099]
        feedback.publish(message)

    timer = witness.create_timer(.005, send_feedback)
    executor = SingleThreadedExecutor()
    executor.add_node(adapter)
    executor.add_node(witness)
    thread = threading.Thread(target=executor.spin)
    thread.start()

    def wait_until(predicate, timeout=4):
        deadline = time.monotonic()+timeout
        while not predicate() and time.monotonic()<deadline:
            time.sleep(.01)
        assert predicate()

    def path():
        message = JointTrajectory()
        message.header.stamp = witness.get_clock().now().to_msg()
        message.joint_names = list(adapter.joint_names)
        first, last = JointTrajectoryPoint(), JointTrajectoryPoint()
        first.positions = [0.]*6
        last.positions = [.02]+[0.]*5
        last.time_from_start.sec = 1
        message.points = [first,last]
        return message

    try:
        assert client.wait_for_service(timeout_sec=4)
        wait_until(lambda: len(adapter.positions) >= 6 and adapter._state_fresh())
        assert commands == [] and not adapter.armed
        adapter.motion_enabled = True  # Synthetic adapter only, no PiPER driver in this domain.
        assert adapter._arm(None, Trigger.Response()).success
        wait_until(lambda: trajectories.get_subscription_count()>0)
        trajectories.publish(path())
        wait_until(lambda: adapter.trajectory is not None)
        wait_until(lambda: len(commands)>0)
        future = client.call_async(Trigger.Request())
        wait_until(future.done)
        assert future.result().success
        assert adapter.armed and adapter.command_hold_paused
        assert adapter.trajectory is None and adapter.pending_gripper_target is None
        time.sleep(.1)  # Drain DDS messages that were published before the ack.
        after_ack = len(commands)
        time.sleep(.2)
        assert len(commands) == after_ack
        assert adapter.trajectory is None
        trajectories.publish(path())  # Only a newly stamped/validated path may resume.
        wait_until(lambda: not adapter.command_hold_paused)
        wait_until(lambda: len(commands)>after_ack)
        adapter._disarm_internal('synthetic external stop')
        future = client.call_async(Trigger.Request())
        wait_until(future.done)
        assert not future.result().success and not adapter.armed
    finally:
        timer.cancel()
        executor.shutdown(timeout_sec=2)
        thread.join(timeout=2)
        adapter.destroy_node()
        witness.destroy_node()
        rclpy.shutdown()
