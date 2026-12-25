/* SPDX-License-Identifier: MIT */
#include "xxemul_win16.h"
#include "xxemul_win16_dialogs.h"

#include <string.h>

enum {
    SND_PLAY_SOUND = 2, MMSYSTEM_VERSION = 5,
    JOY_GET_NUM_DEVS = 101, JOY_GET_DEV_CAPS = 102, JOY_GET_POS = 103, JOY_SET_CALIBRATION = 109,
    WAVE_OUT_GET_NUM_DEVS = 401, WAVE_OUT_LAST = 422,
    WAVE_IN_GET_NUM_DEVS = 501, WAVE_IN_LAST = 512,
    TIME_GET_SYSTEM_TIME = 601, TIME_GET_DEV_CAPS = 604, TIME_BEGIN_PERIOD = 605, TIME_END_PERIOD = 606,
    TIME_GET_TIME = 607,
    MCI_SEND_COMMAND = 701, MCI_SEND_STRING = 702, MCI_GET_DEVICE_ID = 703, MCI_GET_ERROR_STRING = 706,
    MMSYSERR_BADDEVICEID = 2, MMSYSERR_NODRIVER = 6, MCIERR_INVALID_DEVICE_NAME = 263, TIME_MS = 1
};

/* The guest sees no joystick, no wave input, and no MCI device. */
xxemul_status win16_multimedia_api(xxemul_win16 *process, uint16_t ordinal, const uint8_t *args,
                                   uint32_t *value, int *large)
{
    switch (ordinal) {
        case MMSYSTEM_VERSION: *value = 0x030au; return XXEMUL_STATUS_OK;
        case WAVE_OUT_GET_NUM_DEVS: *value = 1u; return XXEMUL_STATUS_OK;
        case SND_PLAY_SOUND: case JOY_GET_NUM_DEVS: case WAVE_IN_GET_NUM_DEVS:
        case MCI_GET_DEVICE_ID: return XXEMUL_STATUS_OK;
        case JOY_GET_DEV_CAPS: case JOY_GET_POS: case JOY_SET_CALIBRATION:
            *value = MMSYSERR_NODRIVER;
            return XXEMUL_STATUS_OK;
        case TIME_GET_TIME:
            *value = win16_tick_count(process);
            *large = 1;
            return XXEMUL_STATUS_OK;
        case TIME_GET_SYSTEM_TIME: {
            uint8_t *time = win16_guest_pointer(process, win16_u32(args + 2u), 6u, 1);
            if (win16_u16(args) < 6u || !time) return XXEMUL_STATUS_OK;
            win16_put16(time, TIME_MS);
            win16_put32(time + 2u, win16_tick_count(process));
            return XXEMUL_STATUS_OK;
        }
        case TIME_GET_DEV_CAPS: {
            uint8_t *caps = win16_guest_pointer(process, win16_u32(args + 2u), 4u, 1);
            if (win16_u16(args) < 4u || !caps) return XXEMUL_STATUS_OK;
            win16_put16(caps, 1u);
            win16_put16(caps + 2u, UINT16_MAX);
            return XXEMUL_STATUS_OK;
        }
        case TIME_BEGIN_PERIOD: case TIME_END_PERIOD: return XXEMUL_STATUS_OK;
        case MCI_SEND_COMMAND: case MCI_SEND_STRING:
            *value = MCIERR_INVALID_DEVICE_NAME;
            *large = 1;
            return XXEMUL_STATUS_OK;
        case MCI_GET_ERROR_STRING: {
            static const char text[] = "The device name is not recognized by the multimedia system.";
            uint16_t capacity = win16_u16(args);
            if (win16_u32(args + 6u) != MCIERR_INVALID_DEVICE_NAME || !capacity) return XXEMUL_STATUS_OK;
            char *target = (char *)win16_guest_pointer(process, win16_u32(args + 2u), capacity, 1);
            if (!target) return XXEMUL_STATUS_ADDRESS_FAULT;
            size_t length = sizeof(text) - 1u < capacity ? sizeof(text) - 1u : (size_t)capacity - 1u;
            memcpy(target, text, length);
            target[length] = 0;
            *value = 1u;
            return XXEMUL_STATUS_OK;
        }
        default: break;
    }
    if (ordinal > WAVE_OUT_GET_NUM_DEVS && ordinal <= WAVE_OUT_LAST) return win16_wave_api(process, ordinal, args, value);
    if (ordinal > WAVE_IN_GET_NUM_DEVS && ordinal <= WAVE_IN_LAST) *value = MMSYSERR_BADDEVICEID;
    return XXEMUL_STATUS_OK;
}
