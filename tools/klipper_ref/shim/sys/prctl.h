// Stand-in for <sys/prctl.h> so Klipper's chelper builds on macOS (the
// thread name is only cosmetic).
#ifndef SHIM_SYS_PRCTL_H
#define SHIM_SYS_PRCTL_H
#define PR_SET_NAME 15
static inline int prctl(int option, ...) { (void)option; return 0; }
#endif
