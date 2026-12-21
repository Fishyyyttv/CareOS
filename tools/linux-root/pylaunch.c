/* /usr/bin/python3.13 on the CareOS-Linux disk.
 *
 * Debian builds its python3.13 executable at a fixed address (0x400000, not
 * position-independent). CareOS keeps its kernel's identity map in the lowest
 * 512 GiB of every address space, so such a program cannot be loaded there.
 * The same interpreter ships as a shared library (Debian's libpython3.13),
 * which loads anywhere: this small position-independent program loads it and
 * runs its main. Built against glibc's dlopen only, so it runs on trixie's libc. */
#include <dlfcn.h>
#include <stdio.h>

int main(int argc, char **argv) {
    void *py = dlopen("libpython3.13.so.1.0", RTLD_NOW | RTLD_GLOBAL);
    if (!py) { fprintf(stderr, "python3: %s\n", dlerror()); return 127; }
    int (*bytes_main)(int, char **) = (int (*)(int, char **))dlsym(py, "Py_BytesMain");
    if (!bytes_main) { fprintf(stderr, "python3: %s\n", dlerror()); return 127; }
    return bytes_main(argc, argv);
}
