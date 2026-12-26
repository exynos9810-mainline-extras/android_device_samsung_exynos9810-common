/*
 * SPDX-FileCopyrightText: 2026 The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

package org.lineageos.homebutton;

import android.os.Bundle;

import com.android.settingslib.widget.IllustrationPreference;
import com.android.settingslib.widget.SettingsBasePreferenceFragment;
import com.android.settingslib.widget.SliderPreference;

public class SettingsFragment extends SettingsBasePreferenceFragment {

    @Override
    public void onCreatePreferences(Bundle savedInstanceState, String rootKey) {
        setPreferencesFromResource(R.xml.home_button_pressure, rootKey);

        IllustrationPreference illustration = findPreference("illustration");
        illustration.setContentDescription(R.string.illustration_description);

        setUpPressure(findPreference("pressure_level"));
        setUpClick(findPreference("click_strength"), findPreference("click_test"));
    }

    private void setUpPressure(SliderPreference slider) {
        slider.setTickVisible(true);
        slider.setHapticFeedbackMode(SliderPreference.HAPTIC_FEEDBACK_MODE_ON_TICKS);

        int current = PressureLevel.read();
        if (current == 0) {
            // The slider starts at 0 and cannot be drawn with a value below its minimum
            slider.setValue(slider.getMin());
            slider.setSummary(R.string.pressure_unavailable);
            slider.setEnabled(false);
            return;
        }
        slider.setValue(current);
        slider.setOnPreferenceChangeListener(
                (preference, value) -> PressureLevel.set(requireContext(), (Integer) value));
    }

    private void setUpClick(SliderPreference slider, ClickTestPreference test) {
        int current = HomeButtonClick.getStrength(requireContext());
        slider.setTickVisible(true);
        slider.setValue(current);
        test.setEnabled(current != HomeButtonClick.STRENGTH_OFF);

        // Each step is felt at its own strength, in place of the usual slider tick
        slider.setOnPreferenceChangeListener((preference, value) -> {
            int strength = (Integer) value;
            if (!HomeButtonClick.setStrength(requireContext(), strength)) {
                return false;
            }
            HomeButtonClick.play(requireContext(), strength);
            test.setEnabled(strength != HomeButtonClick.STRENGTH_OFF);
            return true;
        });
    }
}
