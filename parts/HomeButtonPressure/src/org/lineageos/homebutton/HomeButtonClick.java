/*
 * SPDX-FileCopyrightText: 2026 The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

package org.lineageos.homebutton;

import android.content.Context;
import android.os.UserHandle;
import android.os.VibrationAttributes;
import android.os.VibrationEffect;
import android.os.Vibrator;
import android.provider.Settings;

/**
 * The click felt when the Home button goes down and again when it comes back up.
 *
 * <p>Used by the settings page and, in the system server, by {@link KeyHandler}.
 */
final class HomeButtonClick {

    static final int STRENGTH_OFF = 0;
    static final int STRENGTH_MAX = 5;

    private static final String SETTING = "home_button_click_strength";

    /** The stock kernel drives the motor at its rated maximum for this long. */
    private static final int DURATION_MS = 7;

    /** Amplitude for each strength. The weakest ones still have to be felt in such a short time. */
    private static final int[] AMPLITUDES = {0, 100, 140, 180, 220, 255};

    private static final VibrationAttributes ATTRIBUTES =
            VibrationAttributes.createForUsage(VibrationAttributes.USAGE_HARDWARE_FEEDBACK);

    private HomeButtonClick() {
    }

    static int getStrength(Context context) {
        int strength = Settings.System.getIntForUser(context.getContentResolver(), SETTING,
                STRENGTH_MAX, UserHandle.USER_CURRENT);
        return Math.clamp(strength, STRENGTH_OFF, STRENGTH_MAX);
    }

    static boolean setStrength(Context context, int strength) {
        return Settings.System.putIntForUser(context.getContentResolver(), SETTING, strength,
                UserHandle.USER_CURRENT);
    }

    static void play(Context context, int strength) {
        if (strength == STRENGTH_OFF) {
            return;
        }
        context.getSystemService(Vibrator.class).vibrate(
                VibrationEffect.createOneShot(DURATION_MS, AMPLITUDES[strength]), ATTRIBUTES);
    }
}
