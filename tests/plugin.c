/* A library linked against libGL, to be dlopen()ed with RTLD_LOCAL. */
extern void *glXGetProcAddressARB(const unsigned char *name);
void *plugin_lookup(void) { void *p = glXGetProcAddressARB((const unsigned char *)"glClear"); return p; }
