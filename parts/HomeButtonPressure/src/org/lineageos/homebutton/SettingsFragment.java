/*
 * SPDX-FileCopyrightText: 2026 The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

package org.lineageos.homebutton;

import android.os.Bundle;

import androidx.preference.SeekBarPreference;

import com.android.settingslib.widget.SettingsBasePreferenceFragment;

public class SettingsFragment extends SettingsBasePreferenceFragment {

    @Override
    public void onCreatePreferences(Bundle savedInstanceState, String rootKey) {
        setPreferencesFromResource(R.xml.home_button_pressure, rootKey);

        SeekBarPreference level = findPreference("pressure_level");
        int current = PressureLevel.read();
        if (current == 0) {
            level.setSummary(R.string.pressure_unavailable);
            level.setEnabled(false);
            return;
        }
        level.setValue(current);
        level.setOnPreferenceChangeListener(
                (preference, value) -> PressureLevel.set(requireContext(), (Integer) value));
    }
}
