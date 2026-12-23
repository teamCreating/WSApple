// Cross a cleanup frame and a second caller before entering the handler.
extern volatile int cleanups;
struct Scope {
    int tag;
    ~Scope() { cleanups = cleanups * 10 + tag; }
};

#ifdef UNWIND_THROWER
void raiseError(int value) {
    Scope inner{1};
    if (value) throw value;
}

#else
volatile int cleanups;
void raiseError(int value);

__attribute__((noinline)) static void propagate(int value) {
    Scope outer{2};
    raiseError(value);
}

int main() {
    try {
        propagate(42);
    } catch (int value) {
        if (value != 42) return 1;
        return cleanups == 12 ? 0 : 2;
    }
    return 3;
}
#endif
