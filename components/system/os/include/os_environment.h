#pragma once
#include <stdbool.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Board SHTC3, not CPU temperature. Blocking I2C with timeouts; worker task only. */
bool os_environment_sample(float *temperature, float *humidity);
#ifdef __cplusplus
}
#endif
