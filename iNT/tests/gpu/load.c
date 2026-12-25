// SPDX-License-Identifier: GPL-3.0-or-later
// Ask the firmware dyld to resolve the same bundle as the system Metal loader.
extern void *dlopen(const char *, int);
extern const char *dlerror(void);
extern int printf(const char *, ...);
extern void *objc_getClass(const char *);

int main(void) {
    if (!dlopen("/App/iUWPGPU.bundle/iUWPGPU", 2)) {
        printf("dlopen failed: %s\n", dlerror());
        return 1;
    }
    if (!objc_getClass("IUWPGPUDevice")) return 2;
    printf("arm64e Metal plug-in loaded\n");
    return 0;
}
