/* Minimal link-time stub for Sony's /lib/libsonydl.so so lld emits DT_NEEDED libsonydl.so */
void *dlopen(const char *filename, int flags) { (void)filename; (void)flags; return 0; }
void *dlsym(void *handle, const char *symbol) { (void)handle; (void)symbol; return 0; }
int   dlclose(void *handle) { (void)handle; return 0; }
