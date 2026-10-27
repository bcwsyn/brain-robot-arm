"""Verify the closed actual 5x-reset trial and save its runnable baseline."""
import hashlib
import json
from pathlib import Path
import re
import sqlite3
from rclpy.serialization import deserialize_message
from rosidl_runtime_py.utilities import get_message

root = Path(__file__).resolve().parent
run = json.loads((root/'acceptance_result.json').read_text())
assert run['entry_terminal'] and run['entry_exit'] == run['observer_exit'] == 0
assert not json.loads((root/'real_progress.json').read_text())['recording']
logs = list(map(Path,run['entry_logdirs'])); assert len(logs) == 3
decisions = [json.loads((p/'runtime_recovery_decision.json').read_text()) for p in logs[:-1]]
assert [r['resume_kind'] for r in decisions] == ['fresh_reacquire','frozen_model']
text = (logs[-1]/'visual_stack.log').read_text()
ends = re.findall(r'\[([0-9.]+)\].*STATE -> STOPPED \(RESET_COMPLETE\)',text)
starts = re.findall(r'\[([0-9.]+)\].*Published direct real-arm prepare trajectory \(([0-9.]+) s, ([0-9]+) points',text)
assert len(starts) == len(ends) == 1
actual_s = float(ends[0])-float(starts[0][0])
assert float(starts[0][1]) < 30 and actual_s < 35
entry = (root/'real_entry.log').read_text()
assert 'RESET_COMPLETE 后六轴失能已确认' in entry
post = json.loads((root/'post_completion_state/current_state_summary.json').read_text())
assert post['application_sends_attempted'] == 0 and not any(post['latest']['enabled'])
assert post['latest']['arm_status']['err_code'] == 0 and post['quality']['q_spread_mdeg'] == [0]*6
db = sqlite3.connect('file:'+str(root/'real/real_0.db3')+'?mode=ro',uri=True)
topics = {n:(i,t) for i,n,t in db.execute('select id,name,type from topics')}
def messages(name):
    ident, kind = topics[name]
    for receipt,raw in db.execute('select timestamp,data from messages where topic_id=? order by timestamp',(ident,)):
        yield receipt, deserialize_message(raw,get_message(kind))
trajectory = [m for t,m in messages('/brain_robot_grasp/arm_trajectory')
    if m.points and len(m.joint_names)==6 and max(map(abs,m.points[-1].positions)) == 0.][-1]
origin = list(trajectory.points[0].positions)
nominal_s = trajectory.points[-1].time_from_start.sec+trajectory.points[-1].time_from_start.nanosec*1e-9
old_same_start_s = max(20.,max(map(abs,origin))/.02)
assert abs(nominal_s*5-old_same_start_s) < 1e-7
at = [t for t,m in messages('/brain_robot_visual_control/reason') if m.data == 'RESET_COMPLETE'][-1]
near = [(t,m) for t,m in messages('/joint_states') if abs(t-at) <= 55000000]
t,msg = min(near,key=lambda x:abs(x[0]-at))
pair = dict(zip(msg.name,msg.position)); q = [pair['joint'+str(i)] for i in range(1,7)]
assert max(map(abs,q)) <= .01
assert [m.data for t,m in messages('/brain_robot_grasp/state')].count('CLOSING_GRIPPER') == 1
db.close()
manifest = json.loads((root/'deployment_result.json').read_text())
for p,sha in manifest['sha256'].items(): assert hashlib.sha256(Path(p).read_bytes()).hexdigest() == sha
report = dict(full_original_entry_success=True,entry_exit=0,elapsed_s=run['elapsed_s'],
    real_grasp_lift_place_images_reviewed=True,preclose_CAN_recoveries=2,
    recovery_kinds=[r['resume_kind'] for r in decisions],
    original_same_start_reset_duration_s=old_same_start_s,reset_planned_duration_s=nominal_s,
    reset_actual_start_to_complete_s=actual_s,reset_time_multiplier=5.,
    original_geometric_points_and_rate_guards_unchanged=True,
    joints_near_zero_completion_rad=q,zero_feedback_pair_delta_s=(t-at)*1e-9,
    final_six_axes_disabled=True,final_settled_after_disable_rad=post['latest']['q_driver_rad'],
    post_disable_pose_is_not_claimed_to_remain_zero=True,
    long_term_reliability_proven=False,entire_project_goal_complete=False)
(root/'final_review.json').write_text(json.dumps(report,indent=2))
baseline = dict(name='20261027_cube_auto1_return_recovery_reset5x',
    command='BRAIN_ROBOT_AUTO_START=1 BRAIN_ROBOT_P4_OPEN_LOOP=0 /home/johnwick/start_brain_robot_cube_real.sh',
    sha256=manifest['sha256'],acceptance=report,
    prior_natural_return_recovery_evidence='/home/johnwick/brain_robot_logs/return_zero_fix_20261027.BvP2k5/final_review.json',
    next_stage='Empty cup perception and grasp adaptation; no cup-flow patch deployed yet.')
(root/'baseline_manifest.json').write_text(json.dumps(baseline,indent=2))
print(json.dumps(report),flush=True)
