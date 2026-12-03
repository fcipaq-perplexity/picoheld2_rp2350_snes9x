#pragma once
#define __not_in_flash_func(x) x
#define __no_inline_not_in_flash_func(x) x
#define __not_in_flash(x)
#define tight_loop_contents() do {} while (0)
#define __noinline __attribute__((noinline))
