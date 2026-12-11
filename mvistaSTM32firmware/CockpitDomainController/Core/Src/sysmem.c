/* _sbrk for newlib (FreeRTOS uses its own heap_4 array, newlib heap is almost unused). */
#include <errno.h>
#include <stdint.h>
#include <stddef.h>

extern uint8_t _end;
extern uint8_t _estack;
extern uint32_t _Min_Stack_Size;
static uint8_t *s_brk = &_end;

void *_sbrk(ptrdiff_t incr)
{
    const uint32_t stack_limit = (uint32_t)&_estack - (uint32_t)&_Min_Stack_Size;
    uint8_t *prev = s_brk;
    if ((uint32_t)(s_brk + incr) > stack_limit) {
        errno = ENOMEM;
        return (void *)-1;
    }
    s_brk += incr;
    return prev;
}
