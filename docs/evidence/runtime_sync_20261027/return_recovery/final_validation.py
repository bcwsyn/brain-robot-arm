"""Closed actual-trial validation; no connections or new control actions."""
import json
from pathlib import Path
import sqlite3
from rclpy.serialization import deserialize_message
from rosidl_runtime_py.utilities import get_message

root = Path(__file__).resolve().parent
run = json.loads((root/'acceptance_result.json').read_text())
assert run['entry_terminal'] and run['entry_exit'] == run['observer_exit'] == 0
assert not json.loads((root/'real_progress.json').read_text())['recording']
logs = list(map(Path,run['entry_logdirs'])); assert len(logs) == 2
first, resumed = logs
decision = json.loads((first/'runtime_recovery_decision.json').read_text())
assert decision['eligible'] and decision['resume_kind'] == 'return_zero_only'
assert not decision['checkpoint'] and not decision['old_trajectory_replay']
assert 'CAN_RX_STALLED_3S:' in (first/'can_health.log').read_text()
assert 'CAN_STOP_ACKNOWLEDGED:' in (first/'can_health.log').read_text()
verify = json.loads((resumed/'return_verify.json').read_text())
reset = json.loads((resumed/'return_reset.json').read_text())
assert verify['success'] and reset['success'] and verify['sample_count'] == reset['sample_count'] == 819
assert reset['reset_requests'] == 1 and not reset['actual_zero_confirmed']
journal = (resumed/'runtime_recovery.journal').read_text()
assert 'RETURN\tZERO_REACHED\nRETURN\tDISABLE_STARTED\n' in journal
assert 'STATE\tCLOSING_GRIPPER' not in journal
entry = (root/'real_entry.log').read_text()
assert 'RESET_COMPLETE 后六轴失能已确认' in entry
assert not (resumed/'astra_camera.log').exists() and not (resumed/'cube_detector.log').exists()
connection = sqlite3.connect('file:'+str(root/'real/real_0.db3')+'?mode=ro',uri=True)
topics = {n:(i,t) for i,n,t in connection.execute('select id,name,type from topics')}
def messages(name):
    ident, kind = topics[name]
    for receipt, raw in connection.execute('select timestamp,data from messages where topic_id=? order by timestamp',(ident,)):
        yield receipt, deserialize_message(raw,get_message(kind))
zeros = [(t,m) for t,m in messages('/brain_robot_visual_control/reason') if m.data == 'RESET_COMPLETE']
assert len(zeros) == 1
at = zeros[0][0]
nearby = [(t,m) for t,m in messages('/joint_states') if abs(t-at) <= int(.055e9)]
assert nearby
# Recorder subsamples joints at 20 Hz; independently received reason and
# joint topics can straddle the qualifying full-rate controller sample.
t,msg = min(nearby,key=lambda pair:abs(pair[0]-at))
values = dict(zip(msg.name,msg.position))
q = [values['joint'+str(i)] for i in range(1,7)]
assert max(map(abs,q)) <= .01
states = [m.data for t,m in messages('/brain_robot_grasp/state')]
assert states.count('CLOSING_GRIPPER') == 1
post = json.loads((root/'post_completion_state/current_state_summary.json').read_text())
assert post['application_sends_attempted'] == 0 and not any(post['latest']['enabled'])
assert post['latest']['arm_status']['err_code'] == 0 and post['quality']['q_spread_mdeg'] == [0]*6
report = dict(full_original_entry_success=True,entry_exit=0,elapsed_s=run['elapsed_s'],
    real_grasp_lift_place_images_reviewed=True,natural_return_CAN_stall_recovered=True,
    internal_return_recoveries=1,regrasp_after_recovery=False,camera_restarted_for_return=False,
    whole_path_samples_before_handshake=819,whole_path_samples_after_handshake=819,
    actual_zero_receipt_ns=at,nearest_feedback_delta_s=(t-at)*1e-9,
    joints_near_zero_completion_rad=q,original_zero_tolerance_rad=.01,
    final_six_axes_disabled=True,final_settled_after_disable_rad=post['latest']['q_driver_rad'],
    post_disable_pose_is_not_claimed_to_remain_zero=True,
    note='J5 settled at about 20.6 degrees after the original disable; no new motion command or correction applied.',
    repeated_stability_proven=False,entire_project_goal_complete=False)
connection.close()
(root/'final_review.json').write_text(json.dumps(report,indent=2))
print(json.dumps(report),flush=True)
