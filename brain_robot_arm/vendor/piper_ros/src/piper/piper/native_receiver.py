"""Temporary bounded RX worker on existing SDK socket; stock decoder retained."""
import atexit
import collections
import ctypes
import os
from pathlib import Path
import socket
import struct
import types

import can
from can.interfaces.socketcan import socketcan


class Frame(ctypes.Structure):
    _fields_=[('data_len',ctypes.c_size_t),('control_len',ctypes.c_size_t),
              ('flags',ctypes.c_int),('data',ctypes.c_ubyte*72),
              ('padding',ctypes.c_uint32),('control',ctypes.c_ubyte*128),
              ('enqueued_ns',ctypes.c_uint64)]


class Stats(ctypes.Structure):
    _fields_=[(name,ctypes.c_uint64) for name in (
        'kernel_frames','popped_frames','depth','max_depth','full_waits','recv_calls',
        'socket_drops','max_queue_ns','max_kernel_age_ns','errors','thread_id','policy','nice_value')]+[
        ('last_error',ctypes.c_int),('stopped',ctypes.c_int)]


def libraries():
    path=str(Path(__file__).with_name('libnative_rx.so'))
    fast=ctypes.PyDLL(path,use_errno=True)
    slow=ctypes.CDLL(path,use_errno=True)
    fast.nr_frame_size.restype=ctypes.c_size_t;fast.nr_stats_size.restype=ctypes.c_size_t
    assert fast.nr_frame_size()==ctypes.sizeof(Frame)
    assert fast.nr_stats_size()==ctypes.sizeof(Stats)
    fast.nr_control_offset.restype=ctypes.c_size_t;fast.nr_enqueue_offset.restype=ctypes.c_size_t
    assert fast.nr_control_offset()==Frame.control.offset
    assert fast.nr_enqueue_offset()==Frame.enqueued_ns.offset
    fast.nr_start.argtypes=[ctypes.c_int];fast.nr_start.restype=ctypes.c_void_p
    fast.nr_notify_fd.argtypes=[ctypes.c_void_p];fast.nr_notify_fd.restype=ctypes.c_int
    fast.nr_pop.argtypes=[ctypes.c_void_p,ctypes.POINTER(Frame),ctypes.c_uint];fast.nr_pop.restype=ctypes.c_int
    fast.nr_snapshot.argtypes=[ctypes.c_void_p,ctypes.POINTER(Stats)];fast.nr_snapshot.restype=None
    slow.nr_stop.argtypes=[ctypes.c_void_p];slow.nr_stop.restype=None
    fast.nr_destroy.argtypes=[ctypes.c_void_p];fast.nr_destroy.restype=None
    return fast,slow


def ancillary(raw):
    header=struct.Struct('@Nii');alignment=ctypes.sizeof(ctypes.c_size_t)
    at=0;result=[]
    while at+header.size<=len(raw):
        size,level,kind=header.unpack_from(raw,at)
        if size<header.size or at+size>len(raw):raise RuntimeError('Malformed native ancillary data')
        result.append((level,kind,raw[at+header.size:at+size]))
        at+=(size+alignment-1)//alignment*alignment
    return result


class NativeSocket:
    def __init__(self,original):
        self.original=original
        self.fast,self.slow=libraries()
        self.handle=self.fast.nr_start(original.fileno())
        if not self.handle:
            error=ctypes.get_errno();raise OSError(error,os.strerror(error))
        self.notify_fd=self.fast.nr_notify_fd(self.handle)
        self.frames=(Frame*32)();self.pending=collections.deque()
        self.closed=False;self.joined=False;self.active_receivers=0;self.final_stats={}
        self.returned=0;self.pending_abandoned_on_shutdown=0
        atexit.register(self.close)

    def __getattr__(self,name):return getattr(self.original,name)
    def fileno(self):return self.notify_fd

    def snapshot(self):
        if self.handle:
            raw=Stats();self.fast.nr_snapshot(self.handle,ctypes.byref(raw))
            result={name:getattr(raw,name) for name,_ in Stats._fields_}
        else:result=dict(self.final_stats)
        return {**result,'returned_to_stock_decoder':self.returned,
                'Python_pending_frames':len(self.pending),'native_FIFO_capacity':128,
                'Python_batch_capacity':32,'maximum_combined_userspace_frames':160,
                'pending_abandoned_on_shutdown':self.pending_abandoned_on_shutdown,
                'application_runtime_frames_dropped':0,'CAN_transmissions_by_worker':0,
                'additional_CAN_sockets':0,'closed':self.closed}

    def release_if_closed(self):
        if self.closed and self.joined and self.active_receivers==0 and self.handle:
            raw=Stats();self.fast.nr_snapshot(self.handle,ctypes.byref(raw))
            self.final_stats={name:getattr(raw,name) for name,_ in Stats._fields_}
            self.fast.nr_destroy(self.handle);self.handle=None

    def close(self):
        if self.closed:return
        self.closed=True
        self.pending_abandoned_on_shutdown=len(self.pending);self.pending.clear()
        # Release GIL while joining, so an SDK reader already in select can
        # receive the cancel wakeup and finish before notification FDs close.
        self.slow.nr_stop(self.handle)
        self.joined=True
        self.release_if_closed()
        # Native worker has joined and never closes this borrowed descriptor.
        self.original.close()

    def prefetch(self):
        if self.closed:raise OSError(9,'Native RX socket closed')
        if self.pending:return True
        count=self.fast.nr_pop(self.handle,self.frames,32)
        if count<0:
            error=ctypes.get_errno();raise OSError(error,os.strerror(error))
        for i in range(count):
            frame=self.frames[i]
            assert frame.data_len<=72 and frame.control_len<=128
            self.pending.append((bytes(frame.data[:frame.data_len]),
                ancillary(bytes(frame.control[:frame.control_len])),frame.flags,('can0',)))
        return bool(self.pending)

    def recvmsg(self,bufsize,ancbufsize=0,*args,**kwargs):
        if args or kwargs or bufsize!=socketcan.constants.CANFD_MTU:
            raise RuntimeError('Only original stock capture_message signature supported')
        if not self.prefetch():raise BlockingIOError(11,'Native queue not ready')
        data,items,flags,address=self.pending.popleft()
        used=0;kept=[]
        for item in items:
            size=socket.CMSG_SPACE(len(item[2]))
            if used+size>ancbufsize:flags|=socket.MSG_CTRUNC;break
            used+=size;kept.append(item)
        self.returned+=1
        return data,kept,flags,address


def attach(bus):
    assert isinstance(bus,socketcan.SocketcanBus) and bus.channel=='can0'
    assert not hasattr(bus,'_piper_native_rx')
    # The already-installed overflow observer remains outermost and unchanged.
    outer=bus.socket
    assert hasattr(outer,'_inner') and hasattr(outer,'stats')
    proxy=NativeSocket(outer._inner)
    outer._inner=proxy
    original=bus._recv_internal
    def receive(self,timeout):
        if proxy.closed:raise can.CanOperationError('Native RX socket closed',9)
        proxy.active_receivers+=1
        try:
            try:available=proxy.prefetch()
            except OSError as error:raise can.CanOperationError(str(error),error.errno) from error
            if not available:return original(timeout)
            message=socketcan.capture_message(self.socket,False)
            if message and not message.channel:message.channel=self.channel
            return message,self._is_filtered
        finally:
            proxy.active_receivers-=1
            proxy.release_if_closed()
    bus._recv_internal=types.MethodType(receive,bus)
    bus._piper_native_rx=proxy
    return proxy
