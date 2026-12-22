/*
 * SPDX-FileCopyrightText: 2026 The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

package org.lineageos.homebutton;

import android.content.Context;
import android.os.Handler;
import android.os.HandlerThread;
import android.os.Process;
import android.view.KeyEvent;

import com.android.internal.os.DeviceKeyHandler;

/** Clicks when the pressure sensing Home button is pressed and released. Runs in system_server. */
public class KeyHandler implements DeviceKeyHandler {

    /** KEY_HOMEPAGE, which only the touchscreen's Home button reports. */
    private static final int SCAN_CODE = 172;

    private final Context mContext;
    private final Handler mHandler;

    private long mLastDownTime;
    private int mLastAction = -1;

    public KeyHandler(Context context) {
        mContext = context;
        HandlerThread thread =
                new HandlerThread("HomeButtonClick", Process.THREAD_PRIORITY_URGENT_DISPLAY);
        thread.start();
        mHandler = new Handler(thread.getLooper());
    }

    @Override
    public KeyEvent handleKeyEvent(KeyEvent event) {
        if (event.getKeyCode() == KeyEvent.KEYCODE_HOME && event.getScanCode() == SCAN_CODE
                && event.getRepeatCount() == 0 && !event.isCanceled() && isNew(event)) {
            mHandler.post(() ->
                    HomeButtonClick.play(mContext, HomeButtonClick.getStrength(mContext)));
        }
        return event;
    }

    /** The same event can come by twice, before it is queued and before it is dispatched. */
    private synchronized boolean isNew(KeyEvent event) {
        if (event.getDownTime() == mLastDownTime && event.getAction() == mLastAction) {
            return false;
        }
        mLastDownTime = event.getDownTime();
        mLastAction = event.getAction();
        return true;
    }
}
