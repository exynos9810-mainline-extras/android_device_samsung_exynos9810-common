/*
 * SPDX-FileCopyrightText: 2026 The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

package org.lineageos.homebutton;

import android.content.Context;
import android.content.SharedPreferences;
import android.os.FileUtils;
import android.util.Log;

import androidx.preference.PreferenceManager;

import java.io.File;
import java.io.IOException;

/** The touchscreen's pressure level for the Home button, and the user's choice of it. */
final class PressureLevel {

    private static final String TAG = "HomeButtonPressure";
    private static final String KEY = "pressure_level";
    private static final File DRIVER = new File("/sys/bus/i2c/drivers/sec_ts");
    private static final String NODE = "home_button_pressure";

    private PressureLevel() {
    }

    private static File node() {
        File[] devices = DRIVER.listFiles();
        if (devices != null) {
            for (File device : devices) {
                File node = new File(device, NODE);
                if (node.exists()) {
                    return node;
                }
            }
        }
        return null;
    }

    /** The level in use, or 0 if it cannot be read. */
    static int read() {
        File node = node();
        if (node == null) {
            return 0;
        }
        try {
            return Integer.parseInt(FileUtils.readTextFile(node, 8, null).trim());
        } catch (IOException | NumberFormatException e) {
            Log.e(TAG, "Cannot read the pressure level", e);
            return 0;
        }
    }

    private static boolean write(int level) {
        File node = node();
        if (node == null) {
            return false;
        }
        try {
            FileUtils.stringToFile(node, Integer.toString(level));
            return true;
        } catch (IOException e) {
            Log.e(TAG, "Cannot set the pressure level", e);
            return false;
        }
    }

    private static SharedPreferences preferences(Context context) {
        return PreferenceManager.getDefaultSharedPreferences(
                context.createDeviceProtectedStorageContext());
    }

    static boolean set(Context context, int level) {
        if (!write(level)) {
            return false;
        }
        preferences(context).edit().putInt(KEY, level).apply();
        return true;
    }

    /** Apply the user's choice. Without one the controller keeps its own level. */
    static void restore(Context context) {
        int level = preferences(context).getInt(KEY, 0);
        if (level != 0) {
            write(level);
        }
    }
}
