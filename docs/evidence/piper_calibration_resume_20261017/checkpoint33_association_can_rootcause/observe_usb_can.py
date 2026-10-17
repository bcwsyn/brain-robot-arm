"""Bounded passive USB/CAN observer. NEVER sends CAN or USB requests.

Reads usbmon text and sysfs counters only; stores no camera/other-device data.
Run before the separately authorized, exact interface recovery or original entry.
"""
import argparse, collections, json, os, re, select, struct, time
from pathlib import Path

p=argparse.ArgumentParser();p.add_argument('--output',type=Path,required=True)
p.add_argument('--seconds',type=float,default=180);p.add_argument('--device',default='009')
args=p.parse_args()
if not 0<args.seconds<=900:raise ValueError('duration must be (0,900]')
stream=args.output.open('x');started=time.monotonic();base=Path('/sys/class/net/can0')
fd=os.open('/sys/kernel/debug/usb/usbmon/3u',os.O_RDONLY|os.O_NONBLOCK)
poll=select.poll();poll.register(fd,select.POLLIN)
pending={};counts=collections.Counter();lengths=collections.Counter();status=collections.Counter()
txids=collections.Counter();rxids=collections.Counter();flags=collections.Counter();txlast=[]
malformed_seen=set()
tail=[];buf=b'';next_report=started;last_rx=None;next_stall=0
def emit(r):
    stream.write(json.dumps(dict(epoch=time.time(),elapsed_s=time.monotonic()-started,**r))+'\n');stream.flush()
def counter():
    try:
        return {'ifindex':int((base/'ifindex').read_text()),
                **{k:int((base/'statistics'/f'{k}_packets').read_text()) for k in ('rx','tx')}}
    except (OSError,ValueError) as e:return {'error':str(e)}
emit({'kind':'start','read_only':True,'CAN_frames_sent':0,'USB_requests_sent':0,
      'target_bus':3,'target_device':args.device,'counter':counter()})
try:
    while time.monotonic()-started<args.seconds:
        if poll.poll(100):
            try:data=os.read(fd,65536)
            except BlockingIOError:data=b''
            buf+=data
            lines=buf.split(b'\n');buf=lines.pop()
            for raw in lines:
                v=raw.decode('ascii','replace').split()
                if len(v)<6:continue
                m=re.fullmatch(r'([BCIZ])([io]):3:0*(\d+):(\d+)',v[3])
                if not m or int(m[3])!=int(args.device):continue
                typ,direction,_,endpoint=m.groups();event=v[2];key=typ+direction+endpoint
                counts[key+':'+event]+=1
                record={'kind':'usb','tag':v[0],'event':event,'pipe':v[3],
                        'status':v[4],'length':v[5]}
                payload=b''
                if '=' in v:
                    try:payload=bytes.fromhex(''.join(v[v.index('=')+1:]))
                    except ValueError:pass
                if typ=='B' and direction=='i':
                    if event=='S':pending[v[0]]=time.monotonic()
                    elif event in ('C','E'):
                        pending.pop(v[0],None);status[v[4]]+=1;lengths[v[5]]+=1
                        if event=='C' and v[4]=='0':last_rx=time.monotonic()
                        if len(payload)>=12:
                            echo,canid=struct.unpack('<II',payload[:8]);flags[str(payload[10])]+=1
                            record.update(echo_id=echo,can_id=hex(canid),dlc=payload[8],flags=payload[10])
                            rxids[hex(canid)]+=1
                            signature=(echo,canid,payload[8],payload[9],payload[10])
                            if (payload[9]!=0 or payload[10]&~15 or payload[8]>15) and signature not in malformed_seen and len(malformed_seen)<64:
                                malformed_seen.add(signature)
                                emit(dict(record,kind='unexpected_USB_CAN_header',
                                          prefix_hex=payload[:24].hex()))
                        if v[4] not in ('0','-2','-108'):
                            record['prefix_hex']=payload[:24].hex();emit(record)
                if typ=='B' and direction=='o' and event=='S':
                    if len(payload)>=20:
                        echo,canid=struct.unpack('<II',payload[:8])
                        txids[hex(canid)]+=1
                        record.update(can_id=hex(canid),dlc=payload[8],data=payload[12:20].hex())
                    txlast.append(dict(epoch=time.time(),**record));txlast=txlast[-20:]
                tail.append(record);tail=tail[-12:]
        now=time.monotonic()
        if now>=next_report:
            stalled=last_rx is not None and now-last_rx>2
            emit({'kind':'tick','counter':counter(),'usb_events':dict(counts),
                  'rx_pending_count':len(pending),'rx_complete_status':dict(status),
                  'rx_actual_lengths':dict(lengths),'rx_flags':dict(flags),
                  'last_rx_completion_age_s':None if last_rx is None else now-last_rx,
                  'usb_tx_CAN_ids':dict(txids),
                  'last_tx_CAN':txlast if stalled and now>=next_stall else [],
                  'last_usb_events':tail if stalled and now>=next_stall else []})
            if stalled and now>=next_stall:next_stall=now+10
            next_report=now+1
except KeyboardInterrupt:
    emit({'kind':'interrupted'})
finally:
    emit({'kind':'end','counter':counter(),'usb_events':dict(counts),
          'rx_pending_count':len(pending),'rx_complete_status':dict(status),
          'rx_actual_lengths':dict(lengths),'rx_CAN_ids':dict(rxids),
          'rx_flags':dict(flags),'usb_tx_CAN_ids':dict(txids),
          'last_tx_CAN':txlast,'last_usb_events':tail})
    os.close(fd);stream.close()
print(json.dumps({'output':str(args.output),'elapsed_s':time.monotonic()-started,
                 'usb_tx_CAN_ids':dict(txids),'rx_complete_status':dict(status),
                 'rx_pending_count':len(pending)}))
