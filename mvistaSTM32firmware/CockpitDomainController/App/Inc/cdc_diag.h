#ifndef CDC_DIAG_H
#define CDC_DIAG_H
#include <stdint.h>
void diagnostics_task(void *arg);
void heartbeat_task(void *arg);
/** Register a task handle for stack monitoring. */
void diag_register_task(void *handle);
/** Latest cached health numbers (updated once per second). */
void diag_get_cached(uint32_t *free_heap, uint16_t *min_stack_words, uint16_t *flags);
#endif
