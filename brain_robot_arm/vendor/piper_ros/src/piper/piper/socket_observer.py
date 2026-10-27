"""Receive ancillary-data observer only. Never sends, drains or retries a frame."""
import socket
import struct

# Validated against this Linux installation's asm-generic/socket.h.
SO_RXQ_OVFL=getattr(socket,'SO_RXQ_OVFL',40)
UINT32=struct.Struct('=I')


class ObservedSocket:
    def __init__(self,inner,stats):
        self._inner=inner
        self.stats=stats

    def __getattr__(self,name):
        return getattr(self._inner,name)

    def recvmsg(self,bufsize,ancbufsize=0,*args,**kwargs):
        # Leave the stock timestamp's allocation intact; request room for the
        # additional observer-only uint32 cmsg rather than truncating it.
        data,ancillary,flags,address=self._inner.recvmsg(
            bufsize,ancbufsize+socket.CMSG_SPACE(UINT32.size),*args,**kwargs)
        kept=[]
        self.stats['received_datagrams']+=1
        if flags & socket.MSG_CTRUNC:self.stats['ancillary_truncations']+=1
        for level,kind,value in ancillary:
            if level==socket.SOL_SOCKET and kind==SO_RXQ_OVFL:
                self.stats['overflow_cmsgs']+=1
                if len(value)>=UINT32.size:
                    count=UINT32.unpack_from(value)[0]
                    if count!=self.stats['last_reported_drop_counter']:
                        self.stats['counter_changes']+=1
                    self.stats['last_reported_drop_counter']=count
                    self.stats['maximum_reported_drop_counter']=max(
                        self.stats['maximum_reported_drop_counter'],count)
                else:self.stats['malformed_overflow_cmsgs']+=1
            else:
                # Stock python-can 4.6.1 expects its one timestamp cmsg. Strip
                # ONLY our newly requested counter, not any pre-existing data.
                kept.append((level,kind,value))
        return data,kept,flags,address


class Observer:
    def __init__(self):
        self.sockets=[]
        self.errors=[]
        self.port_initializations=[]

    def attach_port(self,port):
        info=dict(backend_module=type(port).__module__,channel=getattr(port,'channel_name',None))
        self.port_initializations.append(info)
        if info['channel']!='can0':
            info['skipped']='other channel'
            return False
        # The installed SDK exports can_encapsulation_v0_4_0, which has
        # separate RX/TX buses; the old non-exported module has only `bus`.
        bus=getattr(port,'recv_bus',None)
        if bus is None:bus=getattr(port,'bus',None)
        if bus is None:
            info['error']='No initialized SDK receive bus'
            self.errors.append(info['error'])
            return False
        info['attached']=self.attach(bus)
        return info['attached']

    def attach(self,bus):
        original=bus.socket
        if isinstance(original,ObservedSocket):return True
        info=dict(enabled=False,fileno=original.fileno(),
            receive_buffer_bytes_before=original.getsockopt(socket.SOL_SOCKET,socket.SO_RCVBUF),
            received_datagrams=0,overflow_cmsgs=0,counter_changes=0,
            last_reported_drop_counter=0,maximum_reported_drop_counter=0,
            malformed_overflow_cmsgs=0,ancillary_truncations=0)
        try:
            original.setsockopt(socket.SOL_SOCKET,SO_RXQ_OVFL,1)
            info['receive_buffer_bytes_after']=original.getsockopt(socket.SOL_SOCKET,socket.SO_RCVBUF)
            assert info['receive_buffer_bytes_before']==info['receive_buffer_bytes_after']
        except Exception as error:
            info['error']=repr(error)
            self.sockets.append(info)
            return False
        info['enabled']=True
        self.sockets.append(info)
        bus.socket=ObservedSocket(original,info)
        return True

    def snapshot(self):
        return dict(SDK_receive_socket_observation=[dict(info) for info in self.sockets],
            SDK_port_initializations=list(self.port_initializations),
            diagnostic_errors=list(self.errors),
            receive_buffer_size_modified=False,extra_CAN_sockets_opened=0,
            CAN_transmissions_by_observer=0)
