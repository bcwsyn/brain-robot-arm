"""Actual candidate adapter and unchanged typed client, isolated domain79 only.

Synthetic feedback stays inside this domain; command output is a Python sink.
No robot driver, CAN, camera, trajectory, position goal or enable_srv exists.
"""
import json
import os
from pathlib import Path
import subprocess
import sys
import threading
import time
from types import SimpleNamespace
import warnings

import pytest
import rclpy
from rclpy.executors import SingleThreadedExecutor
from sensor_msgs.msg import JointState
from std_msgs.msg import Bool

from test_piper_jog_adapter import MODULE

pytestmark=pytest.mark.skipif(os.environ.get('PIPER_RESPONSE_DELIVERY_DDS_TEST')!='1',
    reason='Explicit isolated DDS test only')


@pytest.mark.parametrize('mode,stage,failures',[
    ('success','gate',1),('success','arm',1),('success','gate',5),
    ('cancel','gate',100),('cancel','arm',100)])
def test_actual_adapter_reply_retry_and_unchanged_client(tmp_path,mode,stage,failures):
    assert os.environ.get('ROS_DOMAIN_ID')=='79'
    assert os.environ.get('ROS_LOCALHOST_ONLY')=='1'
    rclpy.init(args=[])
    node=MODULE.PiperJogAdapter()
    output=[];node.command_publisher=SimpleNamespace(publish=output.append)
    node.command_hold_paused=True  # The original no-output hold, not a fake response.
    calls={'gate':0,'arm':0};attempts={'gate':[],'arm':[]}
    for name,service in [('gate',node.enable_service),('arm',node.arm_service)]:
        original=service.callback
        def callback(request,response,name=name,original=original):
            calls[name]+=1;return original(request,response)
        service.callback=callback
    # Inject only the send warning at the native-send seam. Actual candidate
    # send_response, validity, pending queue, and timers remain unchanged.
    send_once=node._motion_reply_delivery._send_once
    left=[failures]
    def fault_send(sender,response,header):
        name='gate' if response.message.startswith('Motion gate enabled') else 'arm'
        attempts[name].append(id(header))
        def wire(response,header):
            if name==stage and left[0]>0:
                left[0]-=1
                warnings.warn('failed to send response (timeout): isolated injection only',RuntimeWarning)
                return
            sender(response,header)
        return send_once(wire,response,header)
    node._motion_reply_delivery._send_once=fault_send
    path=tmp_path/'result.json';veto=tmp_path/'veto.json';client_log=tmp_path/'client.log'
    cancelled=[False]
    def feed_and_cancel():
        feedback=JointState();feedback.header.stamp=node.get_clock().now().to_msg()
        feedback.name=list(node.joint_names);feedback.position=[0.]*6
        node._joint_state(feedback)
        if mode=='cancel' and node._motion_reply_delivery.pending and not cancelled[0]:
            cancelled[0]=True
            node._emergency_stop(Bool(data=True));veto.write_text('{}')
    timer=node.create_timer(.01,feed_and_cancel)
    feed_and_cancel()
    executor=SingleThreadedExecutor();executor.add_node(node);errors=[]
    def serve():
        try:executor.spin()
        except BaseException as exc:errors.append(repr(exc))
    thread=threading.Thread(target=serve);thread.start()
    process=None
    try:
        with client_log.open('x') as log:
            process=subprocess.Popen([sys.executable,'/home/johnwick/piper_motion_handshake.py',
                'run','--report',str(path),'--token','isolated-actual-adapter','--veto',str(veto)],
                stdout=log,stderr=subprocess.STDOUT)
            code=process.wait(timeout=15)
        report=json.loads(path.read_text())
        assert not errors,errors
        assert report['success']==(mode=='success'),client_log.read_text()
        assert (code==0)==(mode=='success')
        assert calls['gate']==1 and calls['arm']==(1 if mode=='success' or stage=='arm' else 0)
        assert len([event for event in report['events'] if event['event']=='REQUEST_SENT'])==sum(calls.values())
        assert all(not values or len(set(values))==1 for values in attempts.values())
        assert not output
        if mode=='cancel':
            assert cancelled[0] and not node.armed and report['reason']=='STOPPED'
            assert node._motion_reply_delivery.pending is None
        else:
            assert node.armed and node._motion_reply_delivery.pending is None
            assert len(attempts[stage])==failures+1
        (tmp_path/'adapter_counts.json').write_text(json.dumps(dict(calls=calls,
            delivery_attempts={name:len(values) for name,values in attempts.items()},
            no_joint_commands=not output,source_is_actual_candidate=True)))
    finally:
        if process is not None and process.poll() is None:
            process.terminate()
            try:process.wait(timeout=3)
            except subprocess.TimeoutExpired:process.kill();process.wait(timeout=3)
        executor.shutdown(timeout_sec=2);thread.join(timeout=2)
        assert not thread.is_alive()
        node.destroy_node();rclpy.shutdown()
