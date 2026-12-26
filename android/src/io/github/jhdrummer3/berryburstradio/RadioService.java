// Berry Burst Radio for Android: keeps playing with the screen off. A media notification with Play/Pause,
// Stop and the next and previous favorite, also on the lock screen and for headset buttons.
// SPDX-License-Identifier: GPL-3.0-or-later
package io.github.jhdrummer3.berryburstradio;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.Context;
import android.content.Intent;
import android.content.pm.ServiceInfo;
import android.media.MediaMetadata;
import android.media.session.MediaSession;
import android.media.session.PlaybackState;
import android.net.wifi.WifiManager;
import android.os.Build;
import android.os.IBinder;
import android.os.PowerManager;
import org.json.JSONObject;

public final class RadioService extends Service {
  private static final String CHANNEL = "playing";
  private static final int ID = 1;
  private static RadioService running;
  private MediaSession session;
  private PowerManager.WakeLock wake;
  private WifiManager.WifiLock wifi;
  private String shown = "";

  static void update(JSONObject s) {
    if (running != null) running.show(s);
  }

  // Paused or stopped: no longer in the foreground, but the notification stays (Play starts it again).
  static void finish() {
    if (running != null) running.background();
  }

  private void background() {
    releaseLocks();
    if (Build.VERSION.SDK_INT >= 24) stopForeground(STOP_FOREGROUND_DETACH);
    else stopForeground(false);
    shown = "";
    show(Radio.get(this).last);
  }

  private void acquireLocks() {
    if (wake != null && !wake.isHeld()) wake.acquire();
    if (wifi != null && !wifi.isHeld()) wifi.acquire();
  }

  private void releaseLocks() {
    if (wake != null && wake.isHeld()) wake.release();
    if (wifi != null && wifi.isHeld()) wifi.release();
  }

  @Override public void onCreate() {
    super.onCreate();
    running = this;
    NotificationManager nm = getSystemService(NotificationManager.class);
    if (Build.VERSION.SDK_INT >= 26) {
      NotificationChannel ch = new NotificationChannel(CHANNEL, "Playing a station", NotificationManager.IMPORTANCE_LOW);
      ch.setDescription("Shows the station playing, with Play, Pause and Stop.");
      nm.createNotificationChannel(ch);
    }
    session = new MediaSession(this, "Berry Burst Radio");
    session.setCallback(new MediaSession.Callback() {
      @Override public void onPlay() { cmd(Native::togglePlay, false); }
      @Override public void onPause() { cmd(Native::togglePlay, true); }
      @Override public void onStop() { Radio.get(RadioService.this).command(Native::stop); }
      @Override public void onSkipToNext() { Radio.get(RadioService.this).command(() -> Native.nextFavorite(1)); }
      @Override public void onSkipToPrevious() { Radio.get(RadioService.this).command(() -> Native.nextFavorite(-1)); }
    });
    session.setActive(true);
    PowerManager pm = (PowerManager) getSystemService(Context.POWER_SERVICE);
    wake = pm.newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "BerryBurstRadio:playing");
    WifiManager wm = (WifiManager) getApplicationContext().getSystemService(Context.WIFI_SERVICE);
    if (wm != null) wifi = wm.createWifiLock(WifiManager.WIFI_MODE_FULL_HIGH_PERF, "BerryBurstRadio:playing");
  }

  private void cmd(Runnable r, boolean onlyIfActive) {
    Radio radio = Radio.get(this);
    if (radio.last.optBoolean("active") == onlyIfActive) radio.command(r);
  }

  @Override public int onStartCommand(Intent intent, int flags, int startId) {
    Radio.get(this);
    Notification n = build(Radio.get(this).last);
    if (Build.VERSION.SDK_INT >= 29) startForeground(ID, n, ServiceInfo.FOREGROUND_SERVICE_TYPE_MEDIA_PLAYBACK);
    else startForeground(ID, n);
    acquireLocks();
    return START_NOT_STICKY;
  }

  private void show(JSONObject s) {
    String key = s.optString("station") + "\n" + s.optString("title") + "\n" + s.optString("state")
        + "\n" + s.optBoolean("recording");
    if (key.equals(shown)) return;
    shown = key;
    getSystemService(NotificationManager.class).notify(ID, build(s));
  }

  private Notification build(JSONObject s) {
    boolean active = s.optBoolean("active");
    String station = s.optString("station", "Berry Burst Radio");
    String title = s.optString("title");
    String state = s.optString("state");
    String line = !title.isEmpty() ? title : state;
    if (s.optBoolean("recording")) line = "Recording. " + line;
    session.setMetadata(new MediaMetadata.Builder()
        .putString(MediaMetadata.METADATA_KEY_TITLE, title.isEmpty() ? station : title)
        .putString(MediaMetadata.METADATA_KEY_ARTIST, station).build());
    session.setPlaybackState(new PlaybackState.Builder()
        .setActions(PlaybackState.ACTION_PLAY | PlaybackState.ACTION_PAUSE | PlaybackState.ACTION_PLAY_PAUSE
            | PlaybackState.ACTION_STOP | PlaybackState.ACTION_SKIP_TO_NEXT | PlaybackState.ACTION_SKIP_TO_PREVIOUS)
        .setState(active ? PlaybackState.STATE_PLAYING : PlaybackState.STATE_PAUSED,
            PlaybackState.PLAYBACK_POSITION_UNKNOWN, 1f).build());
    Intent open = new Intent(this, MainActivity.class).setFlags(Intent.FLAG_ACTIVITY_SINGLE_TOP);
    PendingIntent openPi = PendingIntent.getActivity(this, 0, open, PendingIntent.FLAG_IMMUTABLE);
    Notification.Builder b = Build.VERSION.SDK_INT >= 26 ? new Notification.Builder(this, CHANNEL)
                                                          : new Notification.Builder(this);
    b.setSmallIcon(R.drawable.ic_notify)
        .setContentTitle(station)
        .setContentText(line)
        .setContentIntent(openPi)
        .setOngoing(active)
        .setVisibility(Notification.VISIBILITY_PUBLIC)
        .addAction(action(R.drawable.ic_prev, "Previous favorite", "prev"))
        .addAction(action(active ? R.drawable.ic_pause : R.drawable.ic_play, active ? "Pause" : "Play", "toggle"))
        .addAction(action(R.drawable.ic_stop, "Stop", "stop"))
        .addAction(action(R.drawable.ic_next, "Next favorite", "next"))
        .setStyle(new Notification.MediaStyle().setMediaSession(session.getSessionToken())
            .setShowActionsInCompactView(1, 2));
    return b.build();
  }

  private Notification.Action action(int icon, String label, String what) {
    Intent i = new Intent(this, ActionReceiver.class).setAction(what);
    PendingIntent pi = PendingIntent.getBroadcast(this, what.hashCode(), i, PendingIntent.FLAG_IMMUTABLE);
    return new Notification.Action.Builder(android.graphics.drawable.Icon.createWithResource(this, icon), label, pi)
        .build();
  }

  @Override public void onDestroy() {
    running = null;
    if (session != null) session.release();
    releaseLocks();
    stopForeground(true);
    super.onDestroy();
  }

  @Override public IBinder onBind(Intent intent) { return null; }
}
