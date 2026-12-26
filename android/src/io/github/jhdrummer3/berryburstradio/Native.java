// Berry Burst Radio for Android: the shared core (libberryburstradio.so), as bridge.cpp offers it.
// Call everything on the main thread, except search and facets, which block (use a background thread).
// SPDX-License-Identifier: GPL-3.0-or-later
package io.github.jhdrummer3.berryburstradio;

final class Native {
  static {
    System.loadLibrary("berryburstradio");
  }

  interface AddressListener {
    void onAddressChecked(String json);
  }

  static AddressListener addressListener;

  static void onAddressChecked(String json) {
    if (addressListener != null) addressListener.onAddressChecked(json);
  }

  static native String start(String dataDir, String musicDir, String country);
  static native void shutdown();
  static native String[] tick();
  static native String status();
  static native String describeNowPlaying();
  static native String helpText();
  static native String appVersion();

  static native void play(String station);
  static native void togglePlay();
  static native void stop();
  static native void resumeLast();
  static native void nextFavorite(int direction);
  static native void toggleFavoriteCurrent();
  static native void addFavorite(String station);
  static native void removeFavorite(String station);
  static native void moveFavorite(int index, int delta);
  static native void setVolume(float v);
  static native void nudgeVolume(float delta);
  static native void toggleMute();
  static native void toggleRecording();
  static native String recordingFolder();
  static native String favorites();
  static native String recents();

  static native String search(String query);
  static native String facets(String kind, String code);
  static native String homeCountry();

  static native void checkAddress(String address, String name);
  static native void addStationByAddress(String station, boolean andPlay);

  static native String radioTypes();
  static native String brands(String category);
  static native String models(String category, String brand);
  static native String currentRadio();
  static native String selectCategory(String category);
  static native String selectBrand(String category, String brand);
  static native void selectProfile(String id);
  static native void toggleOriginalSound();
  static native void setKnobs(String knobs);
  static native void resetKnobs();

  static native String settings();
  static native void setSettings(String json);
  static native void scanInternetNow();
}
