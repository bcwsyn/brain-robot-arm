"""Read only the completed real trial and extract a few unmodified RGB frames."""
import json
from pathlib import Path
import re
import sqlite3
import cv2
from cv_bridge import CvBridge
from rclpy.serialization import deserialize_message
from rosidl_runtime_py.utilities import get_message

root=Path(__file__).resolve().parent
acceptance=json.loads((root/'acceptance_result.json').read_text())
assert acceptance['entry_terminal'] and acceptance['observer_exit']==0
assert not json.loads((root/'real_progress.json').read_text())['recording']
connection=sqlite3.connect(f'file:{root}/real/real_0.db3?mode=ro',uri=True)
topics={name:(ident,kind) for ident,name,kind in connection.execute('select id,name,type from topics')}
def messages(topic):
    ident,kind=topics[topic];cls=get_message(kind)
    for stamp,blob in connection.execute('select timestamp,data from messages where topic_id=? order by timestamp',(ident,)):
        yield stamp,deserialize_message(blob,cls)
states=[]
for stamp,message in messages('/brain_robot_grasp/state'):
    if not states or states[-1]['state']!=message.data:
        states.append({'receipt_ns':stamp,'state':message.data})
commands=[{'receipt_ns':stamp,'position':list(message.position)} for stamp,message in messages('/brain_robot_grasp/gripper_command')]
session_data=[]
for path in acceptance['entry_logdirs']:
    log=Path(path);text=(log/'visual_stack.log').read_text(errors='replace')
    session_data.append({'logdir':path,
        'purpose_events':[line for line in text.splitlines() if 'CENTER_MODEL_PURPOSE ' in line],
        'final_promotion_events':[line for line in text.splitlines() if 'GUIDANCE_FINAL_CENTER_COMMITTED ' in line],
        'freeze_events':[line for line in text.splitlines() if 'TERMINAL_RGBD_TARGET_FROZEN image_stamp=' in line],
        'center_plan_events':[line for line in text.splitlines() if 'LEVEL_CENTER_SELECTED ' in line],
        'close_result':[line for line in text.splitlines() if 'GENTLE_CLOSE_EXIT ' in line],
        'close_feedback_rejections':[line for line in text.splitlines() if 'GENTLE_CLOSE_FEEDBACK_REJECT ' in line],
        'motion_reply_events':[line for line in text.splitlines() if 'MOTION_REPLY_' in line],
        'motion_handshakes':[json.loads(result.read_text()) for result in log.glob('motion_handshake.*/result.json')],
        'can_health':(log/'can_health.log').read_text(errors='replace')})
image_id,image_kind=topics['/camera/color/image_raw'];image_type=get_message(image_kind)
bridge=CvBridge();frames=[]
events={item['state']:item['receipt_ns'] for item in states}
for label,event,offset in [('before_close','CLOSING_GRIPPER',-.2),
        ('lift_start','LIFTING',0.),('lifted','HOLDING',0.),
        ('release_start','RELEASING',0.),('after_release','RELEASE_COMPLETE_HOLDING_SAFE_RETREAT',0.)]:
    if event not in events:continue
    target=events[event]+int(offset*1e9)
    rows=[]
    for order,comparison in [('desc','<='),('asc','>=')]:
        row=connection.execute(f'select timestamp,data from messages where topic_id=? and timestamp{comparison}? order by timestamp {order} limit 1',(image_id,target)).fetchone()
        if row:rows.append(row)
    receipt,blob=min(rows,key=lambda row:abs(row[0]-target))
    message=deserialize_message(blob,image_type)
    path=root/(label+'.png')
    assert not path.exists();assert cv2.imwrite(str(path),bridge.imgmsg_to_cv2(message,'bgr8'))
    frames.append({'label':label,'event':event,'event_receipt_ns':events[event],
        'image_receipt_ns':receipt,'delta_s':(receipt-target)*1e-9,'path':str(path)})
connection.close()
report={'entry_exit':acceptance['entry_exit'],'elapsed_s':acceptance['elapsed_s'],
    'entry_launches':acceptance['launches'],'internal_recovery_count':len(session_data)-1,
    'sessions':session_data,'state_sequence':states,'gripper_commands':commands,'frames':frames,
    'visual_grasp_acceptance_pending':True,'goal_complete':False,
    'purpose_note':'Real run may exercise direct near final freeze without the far-guidance branch.'}
with (root/'acceptance_analysis.json').open('x') as out:json.dump(report,out,ensure_ascii=False,indent=2)
print(json.dumps({k:v for k,v in report.items() if k not in ('sessions','gripper_commands')},ensure_ascii=False,indent=2))
