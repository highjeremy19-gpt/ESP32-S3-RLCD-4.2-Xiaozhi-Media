#include "os_environment.h"
#include "audio_player.h"
bool os_environment_sample(float *temperature, float *humidity) {
    return audio_player_read_environment(temperature, humidity);
}
