// Probe the system framework directly, independent of a game or UIKit.
extern void *MTLCreateSystemDefaultDevice(void);
extern long write(int, const void *, unsigned long);

int main(void) {
    static const char missing[] = "Metal device unavailable\n";
    static const char found[] = "Metal device available\n";
    if (!MTLCreateSystemDefaultDevice()) {
        write(2, missing, sizeof missing - 1);
        return 1;
    }
    write(1, found, sizeof found - 1);
    return 0;
}
