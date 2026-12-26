// Berry Burst Radio for Android: the buttons in the notification.
// SPDX-License-Identifier: GPL-3.0-or-later
package io.github.jhdrummer3.berryburstradio;

import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;

public final class ActionReceiver extends BroadcastReceiver {
  @Override public void onReceive(Context c, Intent i) {
    String a = i.getAction();
    if (a == null) return;
    Radio r = Radio.get(c);
    switch (a) {
      case "toggle": r.command(Native::togglePlay); break;
      case "stop": r.command(Native::stop); break;
      case "next": r.command(() -> Native.nextFavorite(1)); break;
      case "prev": r.command(() -> Native.nextFavorite(-1)); break;
      default: break;
    }
  }
}
