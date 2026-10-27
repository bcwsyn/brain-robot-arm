"""Original adapter methods with message sinks, no ROS node/CAN/hardware."""
from types import SimpleNamespace
import warnings

import pytest
from std_msgs.msg import Bool
from std_srvs.srv import Trigger

from test_piper_jog_adapter import MODULE, takeover_adapter, cancel_hold


def rig(monkeypatch, stage='~/arm', failures=1, error=None):
    node, output=takeover_adapter(monkeypatch)
    clock=[100.]
    monkeypatch.setattr(MODULE.time,'monotonic',lambda:clock[0])
    node.cancel_stamp_ns=node.last_motion_stamp_ns=node._motion_reply_epoch=0
    events=[]
    node._motion_reply_delivery=MODULE.SameRequestReplyDelivery(
        lambda:clock[0],lambda *event:events.append(event))
    calls=[];sends=[];left=[failures]
    def create_service(_kind,name,callback):
        def sender(response,header):
            sends.append((response,header))
            if error:raise error
            if left[0]>0:
                left[0]-=1
                warnings.warn('failed to send response (timeout): injected only',RuntimeWarning)
        return SimpleNamespace(callback=callback,send_response=sender)
    node.create_service=create_service
    original={'~/arm':node._arm,'~/enable_motion':node._enable_motion,
              '~/disarm':node._disarm,'~/disable_motion':node._disable_motion}[stage]
    def counted(request,response):
        calls.append((request,response));return original(request,response)
    service=node._motion_service(stage,counted)
    header=object();response=Trigger.Response()
    def invoke():
        result=service.callback(Trigger.Request(),response)
        service.send_response(result,header)
        return result
    return SimpleNamespace(node=node,output=output,clock=clock,events=events,
        calls=calls,sends=sends,left=left,service=service,header=header,response=response,invoke=invoke)


@pytest.mark.parametrize('stage',['~/arm','~/enable_motion','~/disarm','~/disable_motion'])
@pytest.mark.parametrize('failures',[0,1,5])
def test_same_request_retries_never_repeat_original_business_or_emit(monkeypatch,stage,failures):
    r=rig(monkeypatch,stage,failures)
    result=r.invoke()
    assert result.success and len(r.calls)==1
    snapshot=(dict(r.node.targets),dict(r.node.visual_baseline),r.node.armed,r.node.motion_enabled)
    for _ in range(failures+2):r.node._poll_motion_replies()
    assert len(r.sends)==failures+1 and len(r.calls)==1 and not r.output
    assert all(response is result and header is r.header for response,header in r.sends)
    assert snapshot==(r.node.targets,r.node.visual_baseline,r.node.armed,r.node.motion_enabled)
    assert r.node._motion_reply_delivery.pending is None


@pytest.mark.parametrize('fault',['stale','missing_axis','nonfinite_axis','cancel','emergency','new_motion'])
def test_actual_adapter_invalid_state_cannot_deliver_pending_arm_success(monkeypatch,fault):
    r=rig(monkeypatch);r.invoke();assert r.node._motion_reply_delivery.pending
    if fault=='stale':r.node._state_fresh=lambda:False
    elif fault=='missing_axis':del r.node.positions['joint4']
    elif fault=='nonfinite_axis':r.node.positions['joint4']=float('nan')
    elif fault=='cancel':r.node._trajectory(cancel_hold(101))
    elif fault=='emergency':r.node._emergency_stop(Bool(data=True))
    else:r.node.last_motion_stamp_ns+=1
    r.node._poll_motion_replies()
    assert len(r.calls)==1 and len(r.sends)==1 and not r.output
    assert r.node._motion_reply_delivery.pending is None


def test_new_control_request_invalidates_old_arm_even_if_flags_later_match(monkeypatch):
    r=rig(monkeypatch);r.invoke();old=r.response
    r.node._disarm_internal('test invalidation')
    assert r.node._motion_reply_delivery.pending is None
    new=r.service.callback(Trigger.Request(),Trigger.Response())
    r.service.send_response(new,object())
    assert new.success and old is not new
    for _ in range(3):r.node._poll_motion_replies()
    assert sum(response is old for response,_ in r.sends)==1
    assert len(r.calls)==2 and not r.output


@pytest.mark.parametrize('busy',['trajectory','jog','gripper'])
def test_retries_defer_during_motion_without_touching_original_output_state(monkeypatch,busy):
    r=rig(monkeypatch,'~/enable_motion');r.invoke()
    if busy=='trajectory':r.node.trajectory=object()
    elif busy=='jog':r.node.velocities['joint1']=.01
    else:r.node.pending_gripper_frames=2
    for _ in range(10):r.node._poll_motion_replies()
    assert len(r.sends)==1 and r.node._motion_reply_delivery.pending and not r.output
    r.node.trajectory=None;r.node.velocities['joint1']=0.;r.node.pending_gripper_frames=0
    r.node._poll_motion_replies()
    assert len(r.sends)==2 and len(r.calls)==1 and not r.output


def test_expiry_is_measured_from_original_response_not_renewed_by_retry(monkeypatch):
    r=rig(monkeypatch,failures=100);r.invoke()
    deadline=r.node._motion_reply_delivery.pending['deadline']
    for step in range(1,35):
        r.clock[0]=100.+step;r.node._poll_motion_replies()
        assert r.node._motion_reply_delivery.pending['deadline']==deadline
    r.clock[0]=135.;r.node._poll_motion_replies()
    assert len(r.sends)==35 and len(r.calls)==1 and not r.output
    assert r.node._motion_reply_delivery.pending is None


@pytest.mark.parametrize('moment',['before_return','during_retry'])
def test_cancel_during_send_cannot_requeue_response(monkeypatch,moment):
    r=rig(monkeypatch)
    original=r.node._motion_reply_delivery._send_once
    count=[0]
    def sender(send,response,header):
        count[0]+=1
        result=original(send,response,header)
        if count[0]==(1 if moment=='before_return' else 2):
            r.node._disarm_internal('cancel inside synthetic send')
        return result
    r.node._motion_reply_delivery._send_once=sender
    r.invoke();r.node._poll_motion_replies()
    assert r.node._motion_reply_delivery.pending is None
    assert len(r.calls)==1 and not r.output


def test_unknown_send_exception_is_not_retried_or_hidden(monkeypatch):
    r=rig(monkeypatch,error=RuntimeError('unknown transport failure'))
    with pytest.raises(RuntimeError,match='unknown transport failure'):r.invoke()
    r.node._poll_motion_replies()
    assert len(r.calls)==1 and len(r.sends)==1 and not r.output
    assert r.node._motion_reply_delivery.pending is None


def test_unknown_warning_is_not_treated_as_delivered_or_retryable(monkeypatch):
    events=[];clock=lambda:100.
    delivery=MODULE.SameRequestReplyDelivery(clock,lambda *event:events.append(event))
    def sender(*_):warnings.warn('unknown native warning',RuntimeWarning)
    with pytest.warns(RuntimeWarning,match='unknown native warning'):
        delivery.send('~/arm',sender,Trigger.Response(success=True),object(),lambda:True)
    assert delivery.pending is None and events[-1][0]=='ERROR'


def test_original_negative_arm_reply_is_not_promoted_when_feedback_returns(monkeypatch):
    r=rig(monkeypatch);r.node._state_fresh=lambda:False
    result=r.invoke();assert not result.success
    r.node._state_fresh=lambda:True;r.node._poll_motion_replies()
    assert all(not response.success for response,_ in r.sends)
    assert not r.node.armed and len(r.calls)==1 and not r.output


def test_node_shutdown_clears_pending_without_hardware_or_business_replay(monkeypatch):
    r=rig(monkeypatch);r.invoke()
    monkeypatch.setattr(MODULE.Node,'destroy_node',lambda _:True)
    assert r.node.destroy_node()
    r.node._poll_motion_replies()
    assert r.node._motion_reply_delivery.pending is None and len(r.sends)==1 and not r.output
