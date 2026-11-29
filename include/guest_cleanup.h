#ifndef V2H_GUEST_CLEANUP_H
#define V2H_GUEST_CLEANUP_H
/* Host-owned stack frames for HLE resources held across guest callbacks.
 * Push/pop on the current native thread. A guest thread exit abandons frames
 * before threadExit; cleanup functions must not invoke guest code. */
typedef struct GuestCleanupFrame {
    struct GuestCleanupFrame *previous;
    void (*function)(void *);
    void *context;
} GuestCleanupFrame;
void guest_cleanup_push(GuestCleanupFrame *frame,void (*function)(void *),void *context);
void guest_cleanup_pop(GuestCleanupFrame *frame);
void guest_cleanup_abandon(void);
#endif
