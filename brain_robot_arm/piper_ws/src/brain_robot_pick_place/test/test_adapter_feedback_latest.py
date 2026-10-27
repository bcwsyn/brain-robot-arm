"""Actual adapter DDS queue regression, isolated domain 78; no CAN/robot."""
import importlib.util
import os
from pathlib import Path
import threading
import time

import pytest


@pytest.mark.skipif(os.environ.get('PIPER_ADAPTER_DDS_TEST') != '1',
                    reason='explicit isolated DDS test only')
def test_blocked_adapter_relays_only_latest_true_stamp_and_emits_no_commands():
    assert os.environ.get('ROS_DOMAIN_ID') == '78'
    import rclpy
    from rclpy.executors import SingleThreadedExecutor
    from sensor_msgs.msg import JointState
    source = Path(os.environ.get('PIPER_ADAPTER_UNDER_TEST',
        str(Path(__file__).parents[1]/'scripts/piper_jog_adapter.py')))
    spec = importlib.util.spec_from_file_location('isolated_actual_adapter', source)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    rclpy.init(args=[])
    adapter = module.PiperJogAdapter()
    witness = rclpy.create_node('synthetic_feedback_queue_witness')
    publisher = witness.create_publisher(JointState, '/joint_states', 10)
    forwarded, commands = [], []
    witness.create_subscription(JointState, '/piper_moveit_joint_states', forwarded.append, 10)
    witness.create_subscription(JointState, '/joint_commands', commands.append, 10)
    entered, release = threading.Event(), threading.Event()
    def block():
        entered.set()
        release.wait(timeout=3)
        blocker.cancel()
    blocker = adapter.create_timer(.001, block)
    executor = SingleThreadedExecutor()
    executor.add_node(adapter);executor.add_node(witness)
    spinning = threading.Thread(target=executor.spin)
    spinning.start()
    try:
        assert entered.wait(timeout=2), 'default callback did not enter controlled hold'
        end = time.monotonic()+2
        while publisher.get_subscription_count() == 0 and time.monotonic()<end:
            time.sleep(.01)
        assert publisher.get_subscription_count() > 0
        sent = []
        for index in range(12):
            message = JointState()
            message.header.stamp = witness.get_clock().now().to_msg()
            message.name = [f'joint{i}' for i in range(1,7)]+['gripper']
            message.position = [index*.001]*6+[.0985]
            publisher.publish(message);sent.append(message)
            time.sleep(.01)
        time.sleep(.05)  # All inputs arrived while the adapter callback was held.
        release.set()
        end = time.monotonic()+1
        while not forwarded and time.monotonic()<end:
            time.sleep(.01)
        time.sleep(.1)
        assert len(forwarded) == 1, f'relayed queued obsolete states: {len(forwarded)}'
        assert forwarded[0].header == sent[-1].header
        assert forwarded[0].position[:6] == sent[-1].position[:6]
        assert forwarded[0].name == [f'joint{i}' for i in range(1,9)]
        assert commands == [] and not adapter.armed
    finally:
        release.set();blocker.cancel();executor.shutdown(timeout_sec=2);spinning.join(timeout=2)
        adapter.destroy_node();witness.destroy_node();rclpy.shutdown()
