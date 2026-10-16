/* USB standard GET_STATUS on the verified 1d50:606f adapter.
 * Default read-only; an explicit option may clear only a confirmed halt.
 * No CAN frames, vendor writes, detach, device reset or set-config here.
 */
#include <errno.h>
#include <fcntl.h>
#include <linux/usb/ch9.h>
#include <linux/usbdevice_fs.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <time.h>
#include <unistd.h>

static unsigned read_number(const char *name, unsigned base)
{
  char path[256], value[64];
  snprintf(path, sizeof(path), "/sys/bus/usb/devices/3-2/%s", name);
  FILE *f = fopen(path, "r");
  if (!f || !fgets(value, sizeof(value), f)) {perror(path); exit(2);}
  fclose(f);
  return strtoul(value, NULL, base);
}

int main(int argc, char **argv)
{
  int clear_confirmed_halt = argc == 2 && !strcmp(argv[1], "--clear-confirmed-halt");
  if (argc != 1 && !clear_confirmed_halt) {return 2;}
  unsigned bus = read_number("busnum", 10), dev = read_number("devnum", 10);
  if (read_number("idVendor", 16) != 0x1d50 || read_number("idProduct", 16) != 0x606f) {
    fprintf(stderr, "USB identity mismatch; no ioctl executed\n"); return 2;
  }
  char node[64];
  snprintf(node, sizeof(node), "/dev/bus/usb/%03u/%03u", bus, dev);
  int fd = open(node, O_RDWR | O_CLOEXEC);
  if (fd < 0) {perror(node); return 2;}
  struct stat st;
  if (fstat(fd, &st) || !S_ISCHR(st.st_mode) || major(st.st_rdev) != 189 ||
      minor(st.st_rdev) != (bus-1)*128+dev-1) {
    fprintf(stderr, "USB character-device identity mismatch\n"); close(fd); return 2;
  }
  printf("{\"scope\":\"standard_USB_GET_STATUS\",\"allow_confirmed_halt_clear\":%s,\"sysfs\":\"3-2\","
    "\"vid_pid\":\"1d50:606f\",\"device\":\"%s\",\"ioctl_struct_bytes\":%zu,\"queries\":[",
    clear_confirmed_halt ? "true" : "false", node, sizeof(struct usbdevfs_ctrltransfer));
  int endpoints[] = {-1, 0x81, 0x02};
  for (unsigned i = 0; i < 3; i++) {
    unsigned char data[2] = {0, 0};
    struct usbdevfs_ctrltransfer t = {
      .bRequestType = USB_DIR_IN | USB_TYPE_STANDARD |
        (endpoints[i] < 0 ? USB_RECIP_DEVICE : USB_RECIP_ENDPOINT),
      .bRequest = USB_REQ_GET_STATUS,
      .wValue = 0, .wIndex = endpoints[i] < 0 ? 0 : endpoints[i],
      .wLength = 2, .timeout = 1000, .data = data
    };
    struct timespec before, after;
    clock_gettime(CLOCK_MONOTONIC, &before);
    errno = 0;
    int rc = ioctl(fd, USBDEVFS_CONTROL, &t), error = rc < 0 ? errno : 0;
    clock_gettime(CLOCK_MONOTONIC, &after);
    double elapsed = (after.tv_sec-before.tv_sec)+(after.tv_nsec-before.tv_nsec)/1e9;
    if (i) {printf(",");}
    printf("{\"endpoint\":%d,\"bmRequestType\":%u,\"rc\":%d,\"errno\":%d,"
      "\"error\":\"%s\",\"elapsed_s\":%.6f,\"status\":",
      endpoints[i], t.bRequestType, rc, error, error ? strerror(error) : "", elapsed);
    if (rc == 2) {printf("%u", data[0] | (data[1] << 8));} else {printf("null");}
    printf(",\"endpoint_halted\":");
    if (rc == 2 && endpoints[i] >= 0) {printf("%s", data[0] & 1 ? "true" : "false");}
    else {printf("null");}
    printf(",\"clear_attempted\":%s", clear_confirmed_halt && rc == 2 &&
      endpoints[i] >= 0 && (data[0] & 1) ? "true" : "false");
    if (clear_confirmed_halt && rc == 2 && endpoints[i] >= 0 && (data[0] & 1)) {
      unsigned endpoint = endpoints[i];
      errno = 0;
      int clear_rc = ioctl(fd, USBDEVFS_CLEAR_HALT, &endpoint);
      int clear_error = clear_rc < 0 ? errno : 0;
      data[0] = data[1] = 0;
      int after_rc = ioctl(fd, USBDEVFS_CONTROL, &t);
      printf(",\"clear_rc\":%d,\"clear_errno\":%d,\"after_rc\":%d,\"after_status\":",
        clear_rc, clear_error, after_rc);
      if (after_rc == 2) {printf("%u", data[0] | (data[1] << 8));} else {printf("null");}
    }
    printf("}");
  }
  printf("]}\n");
  close(fd);
  return 0; /* Per-query errors remain explicit, not treated as not-halted. */
}
