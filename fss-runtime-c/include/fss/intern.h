/*
 * fss/intern.h — qname interning for pointer-equality lookups.
 *
 * An interned qname is a stable pointer to a canonical string copy.
 * Two interned qnames are equal iff their pointers are equal — which
 * makes layout slot lookups (the hot path) a sequence of pointer
 * compares rather than strcmps.
 */

#ifndef FSS_INTERN_H
#define FSS_INTERN_H

#ifdef __cplusplus
extern "C" {
#endif

typedef const char *fss_qname_t;

/* Look up or insert a qname.  Returns a stable pointer that lives
 * until fss_intern_shutdown() is called.  Thread-safe. */
fss_qname_t fss_intern(const char *qname);

/* Free the intern table (tests / clean shutdown only). */
void fss_intern_shutdown(void);

#ifdef __cplusplus
}
#endif
#endif
