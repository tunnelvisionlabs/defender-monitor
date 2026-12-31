#include "monitor_recognition.h"
#include "fake_recognition.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Independently specified fictional LED shapes and labels. These are controlled
 * optical inputs, not photographs or evidence of the installed panel's PF font,
 * spacing, padding, brightness, or subtype timing. */
static const unsigned OFF[3] = {0x3f, 0x71, 0x71};
static const unsigned PF_LEFT[3] = {0x73, 0x71, 0};
static const unsigned PF_RIGHT[3] = {0, 0x73, 0x71};
static const unsigned BLANK[3] = {0, 0, 0};
static const unsigned bars[7][4] = {
    {7,3,18,4}, {3,8,4,13}, {3,29,4,13}, {7,45,18,4},
    {25,29,4,13}, {25,8,4,13}, {7,23,18,4},
};
static monitor_calibration_profile_t profile;
static monitor_camera_frame_t frame;
static uint8_t pixels[MONITOR_CAMERA_FRAME_BYTES];

static void rectangle(unsigned x, unsigned y, unsigned w, unsigned h, unsigned rgb)
{
    for (unsigned yy = y; yy < y + h; ++yy) for (unsigned xx = x; xx < x + w; ++xx) {
        const unsigned offset = 2 * (320 * yy + xx);
        pixels[offset] = (uint8_t)(rgb >> 8); pixels[offset + 1] = (uint8_t)rgb;
    }
}
static void paint(const unsigned glyphs[3])
{
    memset(pixels, 0, sizeof(pixels));
    for (unsigned d = 0; d < 3; ++d) for (unsigned bar = 0; bar < 7; ++bar) {
        if ((glyphs[d] & (1U << bar)) == 0) continue;
        rectangle(profile.digits[d].x + bars[bar][0], profile.digits[d].y + bars[bar][1],
                  bars[bar][2], bars[bar][3], 0xf800);
    }
}
static void prepare_fixture(void)
{
    for (unsigned d = 0; d < 3; ++d) {
        profile.digits[d] = (monitor_panel_rect_t){220 - d * 60, 40, 32, 52};
        profile.digit_segments[d].present = 127;
        for (unsigned bar = 0; bar < 7; ++bar) {
            const unsigned x = profile.digits[d].x + bars[bar][0], y = 40 + bars[bar][1];
            profile.digit_segments[d].segment[bar] = (monitor_panel_quad_t){.corner={
                {(uint16_t)x,(uint16_t)y}, {(uint16_t)(x+bars[bar][2]-1),(uint16_t)y},
                {(uint16_t)(x+bars[bar][2]-1),(uint16_t)(y+bars[bar][3]-1)},
                {(uint16_t)x,(uint16_t)(y+bars[bar][3]-1)}}};
        }
    }
    frame = (monitor_camera_frame_t){.data=pixels, .length=sizeof(pixels), .width=320, .height=240,
        .format=MONITOR_CAMERA_RGB565, .controls_revision=1};
    memset(frame.boot_id, 0x11, sizeof(frame.boot_id));
}
static monitor_observation_t observe(const unsigned glyphs[3], int64_t advance)
{
    paint(glyphs); fake_recognition_now += advance;
    ++frame.sequence; frame.capture_started_us = fake_recognition_now - 10000;
    frame.delivered_us = fake_recognition_now;
    monitor_recognition_observe(&frame, &profile, 1);
    monitor_observation_t result; monitor_recognition_get(&result); return result;
}
static monitor_observation_t get(void)
{
    monitor_observation_t result; monitor_recognition_get(&result); return result;
}
static void assert_unknown(monitor_observation_t value)
{
    assert(value.current.state == MONITOR_PANEL_UNKNOWN && value.validity != MONITOR_OBSERVATION_FRESH);
}
static monitor_observation_t confirm_off(void)
{
    assert_unknown(observe(OFF, 100000));
    assert_unknown(observe(OFF, 250000));
    monitor_observation_t value = observe(OFF, 250000);
    assert(value.validity == MONITOR_OBSERVATION_FRESH && value.current.state == MONITOR_PANEL_OFF);
    return value;
}

int main(int argc, char **argv)
{
    assert(argc == 2); const char *scenario = argv[1]; prepare_fixture();
    if (strcmp(scenario, "allocation_failure_cannot_create_a_reading") == 0)
        fake_recognition_allocation_failure = true;
    monitor_recognition_init(frame.boot_id);
    if (strcmp(scenario, "pf_entry_is_immediate_without_tds_or_leds") == 0) {
        monitor_observation_t v = observe(PF_LEFT, 0);
        assert(v.current.state == MONITOR_PANEL_PRESSURE_FAULT && v.validity == MONITOR_OBSERVATION_FRESH);
        assert(v.current.window_start_us == frame.capture_started_us && v.pf_calibrated);
    } else if (strcmp(scenario, "pf_accepts_both_controlled_padding_presentations") == 0) {
        assert(observe(PF_LEFT, 0).current.state == MONITOR_PANEL_PRESSURE_FAULT);
        assert(observe(PF_RIGHT, 100000).current.state == MONITOR_PANEL_PRESSURE_FAULT);
    } else if (strcmp(scenario, "pf_entry_bypasses_off_recovery_delay") == 0) {
        confirm_off();
        const monitor_observation_t value = observe(PF_LEFT,100000);
        assert(value.validity == MONITOR_OBSERVATION_FRESH && value.current.state == MONITOR_PANEL_PRESSURE_FAULT);
        assert(value.confirmed_pf == 1 && value.last_confirmed.state == MONITOR_PANEL_PRESSURE_FAULT);
    } else if (strcmp(scenario, "bar_tip_halos_do_not_replace_center_evidence") == 0) {
        for (unsigned n=0; n<3; ++n) {
            paint(OFF); rectangle(220+7,40+23,3,4,0xf800);
            fake_recognition_now += 250000; ++frame.sequence;
            frame.capture_started_us=fake_recognition_now-10000; frame.delivered_us=fake_recognition_now;
            monitor_recognition_observe(&frame,&profile,1);
        }
        assert(get().current.state == MONITOR_PANEL_OFF);
        const unsigned eight_ff[3]={0x7f,0x71,0x71};
        assert_unknown(observe(eight_ff,100000));
    } else if (strcmp(scenario, "flashing_status_led_does_not_delay_generic_pf") == 0) {
        for (unsigned n = 0; n < 8; ++n) {
            paint(PF_LEFT); rectangle(50, 150, 10, 10, n % 2 == 0 ? 0xf800 : 0);
            fake_recognition_now += 100000; ++frame.sequence;
            frame.capture_started_us = fake_recognition_now - 10000; frame.delivered_us = fake_recognition_now;
            monitor_recognition_observe(&frame, &profile, 1);
            assert(get().current.state == MONITOR_PANEL_PRESSURE_FAULT);
        }
    } else if (strcmp(scenario, "dark_phase_is_unknown_with_historical_fault") == 0) {
        const monitor_observation_t fault = observe(PF_LEFT, 0);
        const monitor_observation_t dark = observe(BLANK, 100000);
        assert_unknown(dark); assert(dark.validity == MONITOR_OBSERVATION_UNREADABLE);
        assert(dark.last_confirmed.state == MONITOR_PANEL_PRESSURE_FAULT &&
               dark.last_confirmed.sequence == fault.current.sequence);
        assert(observe(PF_LEFT, 100000).current.state == MONITOR_PANEL_PRESSURE_FAULT);
    } else if (strcmp(scenario, "partial_characters_never_accumulate_into_pf") == 0) {
        const unsigned p_only[3]={0x73,0,0}, f_only[3]={0,0x71,0};
        for (unsigned n = 0; n < 10; ++n) assert_unknown(observe(n % 2 ? p_only : f_only, 100000));
        assert(get().last_confirmed.state == MONITOR_PANEL_UNKNOWN);
    } else if (strcmp(scenario, "recovery_requires_three_fresh_off_frames_over_500ms") == 0) {
        observe(PF_LEFT, 0); const monitor_observation_t value = confirm_off();
        assert(value.last_confirmed.state == MONITOR_PANEL_OFF);
        assert(value.current.source_us - value.current.window_start_us == 500000);
    } else if (strcmp(scenario, "uncertainty_restarts_recovery_confirmation") == 0) {
        observe(PF_LEFT, 0); assert_unknown(observe(OFF, 100000)); assert_unknown(observe(OFF, 250000));
        assert_unknown(observe(BLANK, 100000));
        assert(get().last_confirmed.state == MONITOR_PANEL_PRESSURE_FAULT);
        confirm_off();
    } else if (strcmp(scenario, "unchanged_off_renews_only_from_new_acquisitions") == 0) {
        monitor_observation_t previous = confirm_off();
        assert(previous.confirmed_off == 1 && previous.degraded == 2 && previous.confirmed_pf == 0);
        for (unsigned n = 0; n < 30; ++n) {
            monitor_observation_t v = observe(OFF, 100000);
            assert(v.current.state == MONITOR_PANEL_OFF && v.current.sequence > previous.current.sequence);
            assert(v.current.window_start_us >= previous.current.window_start_us);
            assert(v.current.source_us - v.current.window_start_us <= 1000000); previous = v;
        }
        assert(get().confirmed_off == 31 && get().degraded == 2 && get().confirmed_pf == 0);
    } else if (strcmp(scenario, "cached_or_backwards_frames_cannot_renew_or_recover") == 0) {
        monitor_observation_t previous = observe(PF_LEFT, 0);
        paint(OFF); fake_recognition_now += 500000;
        monitor_recognition_observe(&frame, &profile, 1); assert_unknown(get());
        ++frame.sequence; monitor_recognition_observe(&frame, &profile, 1); assert_unknown(get());
        assert(get().last_confirmed.sequence == previous.current.sequence);
    } else if (strcmp(scenario, "reads_expire_a_stopped_producer_without_renewal") == 0) {
        const monitor_observation_t fault = observe(PF_LEFT, 0);
        fake_recognition_now = frame.capture_started_us + MONITOR_CAMERA_MAX_AGE_US;
        assert(get().current.state == MONITOR_PANEL_PRESSURE_FAULT);
        ++fake_recognition_now; const monitor_observation_t expired = get();
        assert_unknown(expired); assert(expired.validity == MONITOR_OBSERVATION_STALE);
        assert(expired.last_confirmed.sequence == fault.current.sequence && expired.current.age_us == 1000001);
    } else if (strcmp(scenario, "stale_capture_cannot_confirm_a_fault") == 0) {
        observe(BLANK, 0); paint(PF_LEFT); ++frame.sequence;
        fake_recognition_now += 1000001;
        monitor_recognition_observe(&frame, &profile, 1); assert_unknown(get());
        assert(get().last_confirmed.state == MONITOR_PANEL_UNKNOWN);
    } else if (strcmp(scenario, "expiry_during_processing_cannot_create_history") == 0) {
        paint(PF_LEFT); frame.sequence = 1; frame.capture_started_us = fake_recognition_now - 10000;
        frame.delivered_us = fake_recognition_now; fake_recognition_clock_step = 1000001;
        monitor_recognition_observe(&frame, &profile, 1);
        assert_unknown(get()); assert(get().last_confirmed.state == MONITOR_PANEL_UNKNOWN);
    } else if (strcmp(scenario, "capture_failure_does_not_clear_or_refresh_fault_history") == 0) {
        const monitor_observation_t fault = observe(PF_LEFT, 0);
        monitor_recognition_observe(NULL, NULL, 0); assert_unknown(get());
        assert(get().validity == MONITOR_OBSERVATION_UNAVAILABLE && get().last_confirmed.sequence == fault.current.sequence);
        confirm_off();
    } else if (strcmp(scenario, "missing_calibration_never_uses_cached_geometry") == 0) {
        observe(PF_LEFT, 0); paint(OFF); fake_recognition_now += 100000; ++frame.sequence;
        frame.capture_started_us += 100000; frame.delivered_us += 100000;
        monitor_recognition_observe(&frame, NULL, 0);
        assert_unknown(get()); assert(get().validity == MONITOR_OBSERVATION_UNCALIBRATED);
        assert(!get().pf_calibrated); confirm_off();
    } else if (strcmp(scenario, "unknown_geometry_cannot_establish_pf_or_off") == 0) {
        profile.digit_segments[0].present = 0x3f;
        profile.digit_segments[1].present = profile.digit_segments[2].present = 0x71;
        assert_unknown(observe(PF_LEFT, 0)); assert(!get().pf_calibrated);
        assert(get().validity == MONITOR_OBSERVATION_INCOMPLETE_CALIBRATION);
        for (unsigned n = 0; n < 10; ++n) assert_unknown(observe(OFF, 250000));
    } else if (strcmp(scenario, "extra_strokes_in_unknown_regions_veto_false_off") == 0) {
        profile.digit_segments[0].present = 0x3f;
        profile.digit_segments[1].present = profile.digit_segments[2].present = 0x71;
        const unsigned eight_ff[3] = {0x7f,0x71,0x71}, off_with_e[3] = {0x3f,0x79,0x71};
        for (unsigned n = 0; n < 6; ++n) {
            assert_unknown(observe(eight_ff, 250000)); assert_unknown(observe(off_with_e, 250000));
        }
    } else if (strcmp(scenario, "ambiguous_bar_intensity_is_not_off_or_recovery") == 0) {
        observe(PF_LEFT, 0); paint(OFF);
        rectangle(220+7,40+3,12,4,0); /* Only a fifth of the center samples remain lit. */
        fake_recognition_now += 100000; ++frame.sequence;
        frame.capture_started_us += 100000; frame.delivered_us += 100000;
        monitor_recognition_observe(&frame, &profile, 1);
        assert_unknown(get()); assert(get().uncertain[0] != 0);
        assert(get().last_confirmed.state == MONITOR_PANEL_PRESSURE_FAULT);
    } else if (strcmp(scenario, "unsupported_codes_and_white_glare_remain_unknown") == 0) {
        const unsigned numeric[3]={0x3f,0x3f,0x3f}, startup[3]={0x40,0x40,0x40};
        assert_unknown(observe(numeric, 0)); assert_unknown(observe(startup, 100000));
        memset(pixels, 255, sizeof(pixels)); fake_recognition_now += 100000; ++frame.sequence;
        frame.capture_started_us += 100000; frame.delivered_us += 100000;
        monitor_recognition_observe(&frame, &profile, 1); assert_unknown(get());
    } else if (strcmp(scenario, "invalid_geometry_never_creates_a_reading") == 0) {
        profile.digits[0].width = 500;
        assert_unknown(observe(PF_LEFT, 0)); assert(get().validity == MONITOR_OBSERVATION_INVALID_CALIBRATION);
    } else if (strcmp(scenario, "geometry_and_control_changes_restart_recovery") == 0) {
        observe(PF_LEFT, 0); assert_unknown(observe(OFF, 100000)); assert_unknown(observe(OFF, 250000));
        ++frame.controls_revision; assert_unknown(observe(OFF, 250000));
        assert_unknown(observe(OFF, 250000)); assert(observe(OFF, 250000).current.state == MONITOR_PANEL_OFF);
    } else if (strcmp(scenario, "boot_change_cannot_reuse_old_fault_or_confirmation") == 0) {
        observe(PF_LEFT, 0); memset(frame.boot_id, 0x22, 16); frame.sequence = 0;
        assert_unknown(observe(OFF, 100000)); assert(get().last_confirmed.state == MONITOR_PANEL_UNKNOWN);
    } else if (strcmp(scenario, "long_capture_gap_restarts_off_confirmation") == 0) {
        confirm_off(); assert_unknown(observe(OFF, 1000001));
        assert_unknown(observe(OFF, 250000)); assert(observe(OFF, 250000).current.state == MONITOR_PANEL_OFF);
    } else if (strcmp(scenario, "source_shapes_and_future_timestamps_are_rejected") == 0) {
        observe(PF_LEFT, 0); ++frame.sequence; frame.capture_started_us = fake_recognition_now + 1;
        monitor_recognition_observe(&frame, &profile, 1); assert_unknown(get());
        frame.capture_started_us = fake_recognition_now; frame.length = 1;
        monitor_recognition_observe(&frame, &profile, 1); assert_unknown(get());
    } else if (strcmp(scenario, "allocation_failure_cannot_create_a_reading") == 0) {
        assert_unknown(observe(PF_LEFT, 0)); assert(get().validity == MONITOR_OBSERVATION_NO_MEMORY);
        assert(get().workspace_bytes == 0);
    } else if (strcmp(scenario, "fixed_workspace_and_borrowed_pixels_do_not_grow") == 0) {
        observe(PF_LEFT, 0); memset(pixels, 0, sizeof(pixels));
        assert(get().current.state == MONITOR_PANEL_PRESSURE_FAULT);
        for (unsigned n=0; n<100; ++n) observe(PF_LEFT, 100000);
        monitor_recognition_init(frame.boot_id); assert(fake_recognition_allocations == 1);
        assert(fake_recognition_bytes == MONITOR_RECOGNITION_WORKSPACE_BYTES);
    } else if (strcmp(scenario, "json_separates_expired_state_and_historical_fault") == 0) {
        observe(PF_LEFT, 0); fake_recognition_now += 1000001;
        char json[MONITOR_RECOGNITION_JSON_BYTES];
        assert(monitor_recognition_json(json, sizeof(json)) != 0);
        assert(strstr(json,"\"validity\":\"stale\",\"state\":\"unknown\"") != NULL);
        assert(strstr(json,"\"last_confirmed\":{\"state\":\"pressure_fault\"") != NULL);
        assert(monitor_recognition_json(json, 8) == 0 && monitor_recognition_json(NULL, 0) == 0);
    } else { fprintf(stderr, "Unknown scenario: %s\n",scenario); return 2; }
    puts("passed"); return 0;
}
