/*
 * SPDX-FileCopyrightText: 2026 The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

package org.lineageos.homebutton;

import android.annotation.SuppressLint;
import android.content.Context;
import android.util.AttributeSet;
import android.view.MotionEvent;
import android.widget.Button;

import androidx.preference.PreferenceViewHolder;

import com.android.settingslib.widget.ButtonPreference;

/** A button that clicks like the Home button: once when pressed, once when released. */
public class ClickTestPreference extends ButtonPreference {

    private boolean mTouched;

    public ClickTestPreference(Context context, AttributeSet attrs) {
        super(context, attrs);

        // Accessibility services and keyboards click without touching
        setOnClickListener(view -> {
            if (!mTouched) {
                play();
            }
            mTouched = false;
        });
    }

    @Override
    @SuppressLint("ClickableViewAccessibility")
    public void onBindViewHolder(PreferenceViewHolder holder) {
        super.onBindViewHolder(holder);

        Button button = getButton();
        button.setHapticFeedbackEnabled(false);
        button.setOnTouchListener((view, event) -> {
            switch (event.getActionMasked()) {
                case MotionEvent.ACTION_DOWN:
                    mTouched = true;
                    play();
                    break;
                case MotionEvent.ACTION_UP:
                    play();
                    break;
                case MotionEvent.ACTION_CANCEL:
                    mTouched = false;
                    break;
            }
            return false;
        });
    }

    private void play() {
        HomeButtonClick.play(getContext(), HomeButtonClick.getStrength(getContext()));
    }
}
