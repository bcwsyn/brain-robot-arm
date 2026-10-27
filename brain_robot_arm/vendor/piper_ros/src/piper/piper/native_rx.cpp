#define _GNU_SOURCE 1
#include <sys/socket.h>
#include <sys/eventfd.h>
#include <poll.h>
#include <sched.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <time.h>
#include <atomic>
#include <thread>
#include <cstring>
#include <cerrno>
#include <new>
#include <cstddef>
#include <algorithm>

using U=uint64_t;
constexpr unsigned CAP=128,BATCH=32;
struct Frame {
  size_t data_len,control_len;int flags;
  unsigned char data[72];alignas(cmsghdr) unsigned char control[128];U enqueued_ns;
};
struct Stats {
  U kernel_frames,popped_frames,depth,max_depth,full_waits,recv_calls,
    socket_drops,max_queue_ns,max_kernel_age_ns,errors,thread_id,policy,nice_value;
  int last_error,stopped;
};
static U clock_ns(clockid_t clock) {
  timespec t{};clock_gettime(clock,&t);
  return static_cast<U>(t.tv_sec)*1000000000ULL+static_cast<U>(t.tv_nsec);
}
static void notify(int fd) {
  U one=1;ssize_t result;
  do {result=write(fd,&one,sizeof(one));} while(result<0 && errno==EINTR);
}
static void drain(int fd) {
  U value;ssize_t result;
  do {result=read(fd,&value,sizeof(value));} while(result<0 && errno==EINTR);
}
struct Worker {
  int rx,data,space,cancel;
  Frame ring[CAP]{};
  std::atomic<U> head{0},tail{0},kernel_frames{0},popped_frames{0},max_depth{0},
    full_waits{0},recv_calls{0},socket_drops{0},max_queue{0},max_kernel_age{0},errors{0},tid{0},policy{0},nice_value{0};
  std::atomic<int> failure{0};std::atomic<bool> stopping{false};
  std::thread thread;
  explicit Worker(int fd):rx(fd),data(eventfd(0,EFD_NONBLOCK|EFD_CLOEXEC)),
    space(eventfd(0,EFD_NONBLOCK|EFD_CLOEXEC)),cancel(eventfd(0,EFD_NONBLOCK|EFD_CLOEXEC)){}
  ~Worker(){if(data>=0)close(data);if(space>=0)close(space);if(cancel>=0)close(cancel);}
  void fail(int error) {failure.store(error,std::memory_order_release);errors.fetch_add(1);notify(data);}
  void run() {
    tid.store(static_cast<U>(syscall(SYS_gettid)));
    policy.store(static_cast<U>(sched_getscheduler(0)));
    nice_value.store(static_cast<U>(getpriority(PRIO_PROCESS,0)));
    while(!stopping.load(std::memory_order_acquire)) {
      U h=head.load(std::memory_order_relaxed),t=tail.load(std::memory_order_acquire);
      if(h-t==CAP) {
        full_waits.fetch_add(1);
        drain(space);
        if(head.load()-tail.load(std::memory_order_acquire)<CAP)continue;
        pollfd fds[2]={{space,POLLIN,0},{cancel,POLLIN,0}};
        int status=poll(fds,2,100);
        if(status<0 && errno!=EINTR){fail(errno);break;}
        continue;
      }
      unsigned count=std::min<unsigned>(BATCH,CAP-static_cast<unsigned>(h-t));
      Frame batch[BATCH]{};mmsghdr messages[BATCH]{};iovec vectors[BATCH]{};
      for(unsigned i=0;i<count;++i) {
        vectors[i]={batch[i].data,sizeof(batch[i].data)};
        messages[i].msg_hdr.msg_iov=&vectors[i];messages[i].msg_hdr.msg_iovlen=1;
        messages[i].msg_hdr.msg_control=batch[i].control;
        messages[i].msg_hdr.msg_controllen=sizeof(batch[i].control);
      }
      int received=recvmmsg(rx,messages,count,MSG_DONTWAIT,nullptr);
      recv_calls.fetch_add(1);
      if(received<0) {
        int error=errno;
        if(error==EINTR)continue;
        if(error!=EAGAIN && error!=EWOULDBLOCK){fail(error);break;}
        pollfd fds[2]={{rx,POLLIN,0},{cancel,POLLIN,0}};
        int status=poll(fds,2,100);
        if(status<0 && errno!=EINTR){fail(errno);break;}
        if(status>0 && (fds[0].revents&(POLLERR|POLLHUP|POLLNVAL))) {fail(ENETDOWN);break;}
        continue;
      }
      U stamp=clock_ns(CLOCK_MONOTONIC);
      for(int i=0;i<received;++i) {
        Frame &f=batch[i];f.data_len=messages[i].msg_len;
        f.control_len=messages[i].msg_hdr.msg_controllen;f.flags=messages[i].msg_hdr.msg_flags;
        f.enqueued_ns=stamp;
        for(cmsghdr *c=CMSG_FIRSTHDR(&messages[i].msg_hdr);c;c=CMSG_NXTHDR(&messages[i].msg_hdr,c)) {
          if(c->cmsg_level==SOL_SOCKET && c->cmsg_type==SO_RXQ_OVFL && c->cmsg_len>=CMSG_LEN(sizeof(uint32_t))) {
            uint32_t dropped=0;std::memcpy(&dropped,CMSG_DATA(c),sizeof(dropped));
            socket_drops.store(dropped,std::memory_order_relaxed);
          }
        }
        ring[(h+static_cast<U>(i))%CAP]=f;
      }
      kernel_frames.fetch_add(static_cast<U>(received));
      h+=static_cast<U>(received);head.store(h,std::memory_order_release);
      U depth=h-tail.load(std::memory_order_acquire);
      if(depth>max_depth.load())max_depth.store(depth);
      if(received)notify(data);
    }
    notify(data);
  }
};
extern "C" size_t nr_frame_size(){return sizeof(Frame);}
extern "C" size_t nr_control_offset(){return offsetof(Frame,control);}
extern "C" size_t nr_enqueue_offset(){return offsetof(Frame,enqueued_ns);}
extern "C" size_t nr_stats_size(){return sizeof(Stats);}
extern "C" Worker *nr_start(int fd) {
  int domain=0;socklen_t length=sizeof(domain);
  if(getsockopt(fd,SOL_SOCKET,SO_DOMAIN,&domain,&length)!=0 || (domain!=AF_CAN && domain!=AF_UNIX)){errno=EINVAL;return nullptr;}
  Worker *w=new(std::nothrow) Worker(fd);if(!w){errno=ENOMEM;return nullptr;}
  if(w->data<0 || w->space<0 || w->cancel<0){int error=errno;delete w;errno=error;return nullptr;}
  try {w->thread=std::thread([w](){w->run();});}
  catch(...){delete w;errno=EAGAIN;return nullptr;}
  return w;
}
extern "C" int nr_notify_fd(Worker *w){return w->data;}
extern "C" int nr_pop(Worker *w,Frame *out,unsigned capacity) {
  if(!w || !out || capacity==0 || capacity>BATCH){errno=EINVAL;return -1;}
  if(w->stopping.load(std::memory_order_acquire)){errno=ECANCELED;return -1;}
  U t=w->tail.load(std::memory_order_relaxed),h=w->head.load(std::memory_order_acquire);
  if(h==t) {
    drain(w->data);
    h=w->head.load(std::memory_order_acquire);
    if(h==t){int error=w->failure.load(std::memory_order_acquire);if(error){errno=error;return -1;}return 0;}
  }
  unsigned count=std::min<unsigned>(capacity,static_cast<unsigned>(h-t));
  U now=clock_ns(CLOCK_MONOTONIC),real=clock_ns(CLOCK_REALTIME);
  for(unsigned i=0;i<count;++i) {
    out[i]=w->ring[(t+i)%CAP];
    U age=now-out[i].enqueued_ns;
    if(age>w->max_queue.load())w->max_queue.store(age);
    msghdr header{};header.msg_control=out[i].control;header.msg_controllen=out[i].control_len;
    for(cmsghdr *c=CMSG_FIRSTHDR(&header);c;c=CMSG_NXTHDR(&header,c)) {
      if(c->cmsg_level==SOL_SOCKET && c->cmsg_type==SO_TIMESTAMPNS && c->cmsg_len>=CMSG_LEN(sizeof(timespec))) {
        timespec time{};std::memcpy(&time,CMSG_DATA(c),sizeof(time));
        U kernel=static_cast<U>(time.tv_sec)*1000000000ULL+static_cast<U>(time.tv_nsec);
        if(real>=kernel && real-kernel>w->max_kernel_age.load())w->max_kernel_age.store(real-kernel);
      }
    }
  }
  w->tail.store(t+count,std::memory_order_release);w->popped_frames.fetch_add(count);notify(w->space);
  return static_cast<int>(count);
}
extern "C" void nr_snapshot(Worker *w,Stats *out) {
  U t=w->tail.load(std::memory_order_acquire),h=w->head.load(std::memory_order_acquire);
  *out={w->kernel_frames.load(),w->popped_frames.load(),h-t,w->max_depth.load(),
    w->full_waits.load(),w->recv_calls.load(),w->socket_drops.load(),w->max_queue.load(),
    w->max_kernel_age.load(),w->errors.load(),w->tid.load(),w->policy.load(),w->nice_value.load(),
    w->failure.load(),w->stopping.load()?1:0};
}
extern "C" void nr_stop(Worker *w) {
  if(!w)return;
  w->stopping.store(true,std::memory_order_release);notify(w->cancel);notify(w->space);notify(w->data);
  if(w->thread.joinable())w->thread.join();
}
extern "C" void nr_destroy(Worker *w) {delete w;}
