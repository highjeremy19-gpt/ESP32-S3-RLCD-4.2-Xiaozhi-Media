#include "audio_focus.h"

#include <assert.h>
#include <stdio.h>

static void test_radio_intent(void)
{
    audio_focus_t focus;
    audio_focus_init(&focus);
    assert(audio_focus_current_owner(&focus) == AUDIO_FOCUS_NONE);
    assert(!audio_focus_radio_can_play(&focus));

    audio_focus_set_radio_requested(&focus, true);
    assert(audio_focus_current_owner(&focus) == AUDIO_FOCUS_RADIO);
    assert(audio_focus_radio_can_play(&focus));
    audio_focus_set_radio_requested(&focus, false);
    assert(audio_focus_current_owner(&focus) == AUDIO_FOCUS_NONE);
    assert(!audio_focus_radio_can_play(&focus));
}

static void test_overlapping_sessions(void)
{
    audio_focus_t focus;
    audio_focus_init(&focus);
    audio_focus_set_radio_requested(&focus, true);
    uint64_t voice = audio_focus_acquire(&focus, AUDIO_FOCUS_VOICE);
    uint64_t alarm = audio_focus_acquire(&focus, AUDIO_FOCUS_ALARM);
    assert(voice != 0 && alarm != 0 && voice != alarm);
    assert(audio_focus_current_owner(&focus) == AUDIO_FOCUS_ALARM);
    assert(!audio_focus_radio_can_play(&focus));

    /* Ending voice while the alarm is active must not restart radio. */
    assert(audio_focus_release(&focus, AUDIO_FOCUS_VOICE, voice));
    assert(audio_focus_current_owner(&focus) == AUDIO_FOCUS_ALARM);
    assert(!audio_focus_radio_can_play(&focus));
    assert(audio_focus_release(&focus, AUDIO_FOCUS_ALARM, alarm));
    assert(audio_focus_radio_can_play(&focus));
}

static void test_alarm_ends_before_voice(void)
{
    audio_focus_t focus;
    audio_focus_init(&focus);
    audio_focus_set_radio_requested(&focus, true);
    uint64_t voice = audio_focus_acquire(&focus, AUDIO_FOCUS_VOICE);
    uint64_t alarm = audio_focus_acquire(&focus, AUDIO_FOCUS_ALARM);
    assert(audio_focus_release(&focus, AUDIO_FOCUS_ALARM, alarm));
    assert(audio_focus_current_owner(&focus) == AUDIO_FOCUS_VOICE);
    assert(!audio_focus_radio_can_play(&focus));
    assert(audio_focus_release(&focus, AUDIO_FOCUS_VOICE, voice));
    assert(audio_focus_radio_can_play(&focus));
}

static void test_stop_during_voice_does_not_resume(void)
{
    audio_focus_t focus;
    audio_focus_init(&focus);
    audio_focus_set_radio_requested(&focus, true);
    uint64_t voice = audio_focus_acquire(&focus, AUDIO_FOCUS_VOICE);
    audio_focus_set_radio_requested(&focus, false);
    assert(audio_focus_release(&focus, AUDIO_FOCUS_VOICE, voice));
    assert(!audio_focus_radio_can_play(&focus));
    assert(audio_focus_current_owner(&focus) == AUDIO_FOCUS_NONE);
}

static void test_later_play_during_voice_can_resume(void)
{
    audio_focus_t focus;
    audio_focus_init(&focus);
    uint64_t voice = audio_focus_acquire(&focus, AUDIO_FOCUS_VOICE);
    audio_focus_set_radio_requested(&focus, true);
    assert(!audio_focus_radio_can_play(&focus));
    assert(audio_focus_release(&focus, AUDIO_FOCUS_VOICE, voice));
    assert(audio_focus_radio_can_play(&focus));
}

static void test_replaced_session_ignores_old_release(void)
{
    audio_focus_t focus;
    audio_focus_init(&focus);
    audio_focus_set_radio_requested(&focus, true);
    uint64_t old_voice = audio_focus_acquire(&focus, AUDIO_FOCUS_VOICE);
    uint64_t new_voice = audio_focus_acquire(&focus, AUDIO_FOCUS_VOICE);
    assert(old_voice != new_voice);
    assert(!audio_focus_release(&focus, AUDIO_FOCUS_VOICE, old_voice));
    assert(!audio_focus_release(&focus, AUDIO_FOCUS_ALARM, new_voice));
    assert(!audio_focus_radio_can_play(&focus));
    assert(audio_focus_release(&focus, AUDIO_FOCUS_VOICE, new_voice));
    assert(audio_focus_radio_can_play(&focus));
    assert(!audio_focus_release(&focus, AUDIO_FOCUS_VOICE, new_voice));
}

static void test_other_audio_retains_ownership(void)
{
    audio_focus_t focus;
    audio_focus_init(&focus);
    audio_focus_set_radio_requested(&focus, true);
    uint64_t other = audio_focus_acquire(&focus, AUDIO_FOCUS_OTHER);
    uint64_t voice = audio_focus_acquire(&focus, AUDIO_FOCUS_VOICE);
    assert(audio_focus_current_owner(&focus) == AUDIO_FOCUS_VOICE);
    assert(audio_focus_release(&focus, AUDIO_FOCUS_VOICE, voice));
    assert(audio_focus_current_owner(&focus) == AUDIO_FOCUS_OTHER);
    assert(!audio_focus_radio_can_play(&focus));
    assert(audio_focus_release(&focus, AUDIO_FOCUS_OTHER, other));
    assert(audio_focus_radio_can_play(&focus));
}

static void test_invalid_owner_and_token(void)
{
    audio_focus_t focus;
    audio_focus_init(&focus);
    assert(audio_focus_acquire(&focus, AUDIO_FOCUS_NONE) == 0);
    assert(audio_focus_acquire(&focus, AUDIO_FOCUS_RADIO) == 0);
    assert(audio_focus_acquire(&focus, (audio_focus_owner_t)-1) == 0);
    assert(audio_focus_acquire(&focus, (audio_focus_owner_t)99) == 0);
    assert(!audio_focus_release(&focus, AUDIO_FOCUS_VOICE, 0));
    assert(!audio_focus_release(&focus, AUDIO_FOCUS_VOICE, 1));
    assert(!audio_focus_release(&focus, (audio_focus_owner_t)99, 1));
    assert(audio_focus_current_owner(&focus) == AUDIO_FOCUS_NONE);
}

int main(void)
{
    test_radio_intent();
    test_overlapping_sessions();
    test_alarm_ends_before_voice();
    test_stop_during_voice_does_not_resume();
    test_later_play_during_voice_can_resume();
    test_replaced_session_ignores_old_release();
    test_other_audio_retains_ownership();
    test_invalid_owner_and_token();
    puts("audio_focus: 8 tests passed");
    return 0;
}
