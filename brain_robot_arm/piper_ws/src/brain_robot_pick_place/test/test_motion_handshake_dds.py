"""Real typed service replies in isolated domain 79. No robot/driver/CAN."""
import importlib.util
import os
from pathlib import Path
import subprocess
import sys
import threading
import time

import pytest

pytestmark=pytest.mark.skipif(os.environ.get('PIPER_MOTION_ACK_DDS_TEST')!='1',
    reason='explicit isolated DDS test only')
HELPER=Path(os.environ.get('PIPER_MOTION_HELPER_UNDER_TEST',
    str(Path.home()/'piper_motion_handshake.py')))


@pytest.mark.parametrize('mode',['late_arm_reply','negative_replies','veto_pending'])
def test_actual_typed_helper_against_isolated_trigger_servers(tmp_path,mode):
    assert os.environ.get('ROS_DOMAIN_ID')=='79'
    import rclpy
    from rclpy.executors import SingleThreadedExecutor
    from std_srvs.srv import Trigger
    spec=importlib.util.spec_from_file_location('isolated_actual_motion_helper',HELPER)
    helper=importlib.util.module_from_spec(spec);spec.loader.exec_module(helper)
    rclpy.init(args=[])
    node=rclpy.create_node('isolated_motion_reply_server')
    calls=[];gate_seen=threading.Event()
    def gate(_request,response):
        calls.append(helper.GATE);gate_seen.set()
        if mode=='veto_pending':time.sleep(.5)
        response.success=mode!='negative_replies';response.message='isolated explicit gate reply'
        return response
    def arm(_request,response):
        calls.append(helper.ARM)
        if mode=='late_arm_reply':time.sleep(6.)
        response.success=True;response.message='isolated explicit arm reply'
        return response
    servers=[node.create_service(Trigger,helper.GATE,gate),node.create_service(Trigger,helper.ARM,arm)]
    executor=SingleThreadedExecutor();executor.add_node(node)
    thread=threading.Thread(target=executor.spin);thread.start()
    path=tmp_path/'result.json';veto=tmp_path/'veto';output=tmp_path/'client.log'
    process=None
    try:
        with output.open('w') as stream:
            process=subprocess.Popen([sys.executable,str(HELPER),'run','--report',str(path),
                '--token','isolated-current','--veto',str(veto)],stdout=stream,stderr=subprocess.STDOUT)
            assert gate_seen.wait(timeout=10),output.read_text()
            if mode=='veto_pending':veto.write_text('{}')
            code=process.wait(timeout=20)
        if mode=='late_arm_reply':
            assert code==0,output.read_text()
            assert calls==[helper.GATE,helper.ARM]
            assert helper.validate_report(path,'isolated-current')
        else:
            assert code!=0 and not helper.validate_report(path,'isolated-current')
            assert calls==[helper.GATE]*(3 if mode=='negative_replies' else 1)
    finally:
        if process is not None and process.poll() is None:
            process.terminate()
            try:process.wait(timeout=3)
            except subprocess.TimeoutExpired:process.kill();process.wait(timeout=3)
        executor.shutdown(timeout_sec=2);thread.join(timeout=2)
        node.destroy_node();rclpy.shutdown()
