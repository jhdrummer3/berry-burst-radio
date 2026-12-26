// Berry Burst Radio for Android: one https request for the core (platform_android.cpp), through Android's
// own HttpURLConnection. One hop: the core follows redirects itself.
// SPDX-License-Identifier: GPL-3.0-or-later
package io.github.jhdrummer3.berryburstradio;

import java.io.InputStream;
import java.io.OutputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.util.ArrayList;
import java.util.List;
import java.util.Map;

final class Net {
  int status;            // 0 when it failed
  String statusLine = "";
  String[] headers = new String[0];  // name, value, name, value...
  String error = "";
  private HttpURLConnection conn;
  private InputStream in;
  private volatile boolean cancelled;

  static Net open(String url, String method, byte[] body, String[] hdrs, int connectMs, int readMs) {
    Net n = new Net();
    try {
      HttpURLConnection c = (HttpURLConnection) new URL(url).openConnection();
      n.conn = c;
      c.setInstanceFollowRedirects(false);
      c.setConnectTimeout(connectMs);
      c.setReadTimeout(readMs);
      c.setUseCaches(false);
      c.setRequestMethod(method);
      for (int i = 0; i + 1 < hdrs.length; i += 2) c.setRequestProperty(hdrs[i], hdrs[i + 1]);
      if (body != null) {
        c.setDoOutput(true);
        c.setFixedLengthStreamingMode(body.length);
        OutputStream o = c.getOutputStream();
        o.write(body);
        o.close();
      }
      n.status = c.getResponseCode();
      String line = c.getHeaderField(0);
      n.statusLine = line != null ? line : ("HTTP/1.1 " + n.status);
      List<String> h = new ArrayList<>();
      for (Map.Entry<String, List<String>> e : c.getHeaderFields().entrySet()) {
        if (e.getKey() == null) continue;
        for (String v : e.getValue()) {
          h.add(e.getKey());
          h.add(v);
        }
      }
      n.headers = h.toArray(new String[0]);
      n.in = n.status >= 400 ? c.getErrorStream() : c.getInputStream();
    } catch (Exception e) {
      n.status = 0;
      n.error = describe(e);
      if (n.conn != null) n.conn.disconnect();
    }
    return n;
  }

  // >0 bytes read, 0 at the end, -1 on an error or when cancelled.
  int read(byte[] buf, int max) {
    if (cancelled) return -1;
    if (in == null) return 0;
    try {
      int r = in.read(buf, 0, max);
      return r < 0 ? 0 : (r == 0 ? read(buf, max) : r);
    } catch (Exception e) {
      error = cancelled ? "Cancelled" : describe(e);
      return -1;
    }
  }

  void cancel() {
    cancelled = true;
    new Thread(() -> {
      try {
        if (in != null) in.close();
      } catch (Exception ignored) {
      }
      if (conn != null) conn.disconnect();
    }).start();
  }

  private static String describe(Exception e) {
    String m = e.getMessage();
    if (e instanceof java.net.SocketTimeoutException) return "The station took too long to answer";
    if (e instanceof java.net.UnknownHostException) return "The address couldn't be found (no internet?)";
    if (e instanceof javax.net.ssl.SSLException) return "The secure connection failed" + (m != null ? ": " + m : "");
    return m != null ? m : e.getClass().getSimpleName();
  }
}
