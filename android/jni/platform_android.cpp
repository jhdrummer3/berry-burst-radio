// Berry Burst Radio for Android: the platform functions of core/platform.h.
//  - https://  : Android's own HttpURLConnection (Java, through JNI), one hop, no automatic redirects.
//  - MP3, AAC  : Android's own decoders (NDK AMediaCodec). Ogg Vorbis is the core's own decoder.
//  - Sound     : AAudio, float stereo, the default output (it follows headphones and Bluetooth).
//  - Recording : Android's own AAC encoder (AMediaCodec); core/recorder.cpp writes the .m4a file.
// SPDX-License-Identifier: GPL-3.0-or-later
#include <aaudio/AAudio.h>
#include <android/log.h>
#include <jni.h>
#include <media/NdkMediaCodec.h>
#include <media/NdkMediaFormat.h>
#include <pthread.h>
#include <signal.h>
#include <sys/stat.h>

#include <algorithm>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>

#include "android_glue.h"
#include "common.h"
#include "frames.h"
#include "platform.h"

namespace wd {

// ---- set by the bridge before the core starts -----------------------------------------------------
static std::string g_dataDir, g_musicDir, g_country;
static JavaVM* g_vm = nullptr;
static jclass g_netClass = nullptr;
static jmethodID g_netOpen = nullptr, g_netRead = nullptr, g_netCancel = nullptr;
static jfieldID g_netStatus = nullptr, g_netStatusLine = nullptr, g_netHeaders = nullptr, g_netError = nullptr;

void androidSetPaths(const std::string& dataDir, const std::string& musicDir, const std::string& country) {
  g_dataDir = dataDir;
  g_musicDir = musicDir;
  g_country = country;
}

static pthread_key_t g_detachKey;
static void detachThread(void*) {
  if (g_vm) g_vm->DetachCurrentThread();
}

void androidInitJava(JavaVM* vm, JNIEnv* env, jclass netClass) {
  g_vm = vm;
  pthread_key_create(&g_detachKey, detachThread);
  g_netClass = (jclass)env->NewGlobalRef(netClass);
  g_netOpen = env->GetStaticMethodID(g_netClass, "open",
                                     "(Ljava/lang/String;Ljava/lang/String;[B[Ljava/lang/String;II)L"
                                     "io/github/jhdrummer3/berryburstradio/Net;");
  g_netRead = env->GetMethodID(g_netClass, "read", "([BI)I");
  g_netCancel = env->GetMethodID(g_netClass, "cancel", "()V");
  g_netStatus = env->GetFieldID(g_netClass, "status", "I");
  g_netStatusLine = env->GetFieldID(g_netClass, "statusLine", "Ljava/lang/String;");
  g_netHeaders = env->GetFieldID(g_netClass, "headers", "[Ljava/lang/String;");
  g_netError = env->GetFieldID(g_netClass, "error", "Ljava/lang/String;");
}

// The JNIEnv of this thread; threads the core started are attached once and detached when they end.
static JNIEnv* jniEnv() {
  JNIEnv* env = nullptr;
  if (g_vm->GetEnv((void**)&env, JNI_VERSION_1_6) == JNI_OK) return env;
  if (g_vm->AttachCurrentThread(&env, nullptr) != JNI_OK) return nullptr;
  pthread_setspecific(g_detachKey, (void*)1);
  return env;
}

static std::string jstr(JNIEnv* env, jstring s) {
  if (!s) return std::string();
  const char* c = env->GetStringUTFChars(s, nullptr);
  std::string out = c ? c : "";
  if (c) env->ReleaseStringUTFChars(s, c);
  return out;
}

std::string platformName() { return "Android"; }

std::string platformAppDataDir() {
  mkdir(g_dataDir.c_str(), 0700);
  return g_dataDir;
}

std::string platformCountryCode() { return g_country; }

void platformInitNetworking() { signal(SIGPIPE, SIG_IGN); }

std::string platformMusicFolder() {
  mkdir(g_musicDir.c_str(), 0755);
  return g_musicDir;
}

bool platformOpenFolder(const std::string&) { return false; }  // the Android screen tells where the files are

// ------------------------------------------------------------------------------------------------
// https through Net.java
namespace {

class JavaHttps : public HttpConnection {
 public:
  explicit JavaHttps(jobject net) : net_(net) {}
  ~JavaHttps() override {
    JNIEnv* env = jniEnv();
    if (env && net_) env->DeleteGlobalRef(net_);
    if (env && jbuf_) env->DeleteGlobalRef(jbuf_);
  }
  const HttpResponseHead& head() const override { return head_; }
  int read(uint8_t* buf, int maxBytes) override {
    JNIEnv* env = jniEnv();
    if (!env || cancelled_) return -1;
    int want = std::min(maxBytes, 65536);
    if (!jbuf_ || jbufLen_ < want) {
      if (jbuf_) env->DeleteGlobalRef(jbuf_);
      jbyteArray local = env->NewByteArray(want);
      jbuf_ = (jbyteArray)env->NewGlobalRef(local);
      env->DeleteLocalRef(local);
      jbufLen_ = want;
    }
    int n = env->CallIntMethod(net_, g_netRead, jbuf_, want);
    if (env->ExceptionCheck()) {
      env->ExceptionClear();
      n = -1;
    }
    if (n > 0) env->GetByteArrayRegion(jbuf_, 0, n, (jbyte*)buf);
    if (n < 0) {
      jstring e = (jstring)env->GetObjectField(net_, g_netError);
      error_ = jstr(env, e);
      if (e) env->DeleteLocalRef(e);
    }
    return n;
  }
  void cancel() override {
    cancelled_ = true;
    JNIEnv* env = jniEnv();
    if (env && net_) {
      env->CallVoidMethod(net_, g_netCancel);
      if (env->ExceptionCheck()) env->ExceptionClear();
    }
  }
  std::string error() const override { return error_; }

  HttpResponseHead head_;
  jobject net_ = nullptr;
  jbyteArray jbuf_ = nullptr;
  int jbufLen_ = 0;
  std::atomic<bool> cancelled_{false};
  std::string error_;
};

}  // namespace

std::unique_ptr<HttpConnection> platformOpenHttps(const HttpRequest& req, std::string& err,
                                                  const std::atomic<bool>* cancel) {
  if (cancel && cancel->load()) {
    err = "Cancelled";
    return nullptr;
  }
  JNIEnv* env = jniEnv();
  if (!env || !g_netOpen) {
    err = "Couldn't start a secure connection";
    return nullptr;
  }
  env->PushLocalFrame(64);
  jstring url = env->NewStringUTF(req.url.c_str());
  jstring method = env->NewStringUTF(req.method.c_str());
  jbyteArray body = nullptr;
  if (req.method == "POST") {
    body = env->NewByteArray((jsize)req.body.size());
    env->SetByteArrayRegion(body, 0, (jsize)req.body.size(), (const jbyte*)req.body.data());
  }
  jclass strClass = env->FindClass("java/lang/String");
  jobjectArray hdrs = env->NewObjectArray((jsize)(req.headers.size() * 2 + 2), strClass, nullptr);
  jsize k = 0;
  env->SetObjectArrayElement(hdrs, k++, env->NewStringUTF("User-Agent"));
  env->SetObjectArrayElement(hdrs, k++, env->NewStringUTF(userAgent().c_str()));
  for (auto& h : req.headers) {
    env->SetObjectArrayElement(hdrs, k++, env->NewStringUTF(h.first.c_str()));
    env->SetObjectArrayElement(hdrs, k++, env->NewStringUTF(h.second.c_str()));
  }
  jobject net = env->CallStaticObjectMethod(g_netClass, g_netOpen, url, method, body, hdrs,
                                            (jint)req.connectTimeoutMs, (jint)req.readTimeoutMs);
  if (env->ExceptionCheck()) {
    env->ExceptionClear();
    net = nullptr;
  }
  std::unique_ptr<JavaHttps> c;
  if (net) {
    jstring e = (jstring)env->GetObjectField(net, g_netError);
    std::string error = jstr(env, e);
    int status = env->GetIntField(net, g_netStatus);
    if (status <= 0) {
      err = error.empty() ? std::string("Couldn't connect") : error;
    } else {
      c.reset(new JavaHttps(env->NewGlobalRef(net)));
      c->head_.status = status;
      c->head_.statusLine = jstr(env, (jstring)env->GetObjectField(net, g_netStatusLine));
      jobjectArray h = (jobjectArray)env->GetObjectField(net, g_netHeaders);
      jsize n = h ? env->GetArrayLength(h) : 0;
      for (jsize i = 0; i + 1 < n; i += 2) {
        std::string name = jstr(env, (jstring)env->GetObjectArrayElement(h, i));
        for (auto& ch : name) ch = (char)tolower((unsigned char)ch);
        c->head_.headers.push_back({name, jstr(env, (jstring)env->GetObjectArrayElement(h, i + 1))});
      }
    }
  } else {
    err = "Couldn't start a secure connection";
  }
  env->PopLocalFrame(nullptr);
  if (c && cancel && cancel->load()) {
    err = "Cancelled";
    return nullptr;
  }
  return std::unique_ptr<HttpConnection>(c.release());
}

// ------------------------------------------------------------------------------------------------
// Decoder: the core's frame parser splits the MP3 / ADTS stream into frames; Android's decoder makes PCM.
namespace {

class AndroidDecoder : public Decoder {
 public:
  ~AndroidDecoder() override { closeCodec(); }

  bool open(Codec codec, std::string& err) override {
    if (codec != Codec::MP3 && codec != Codec::AAC) {
      err = "this format isn't decoded by Android";
      return false;
    }
    codec_ = codec;
    return true;
  }

  bool feed(const uint8_t* data, size_t len, const std::function<void(const PcmBlock&)>& out,
            std::string& err) override {
    buf_.insert(buf_.end(), data, data + len);
    size_t pos = 0;
    while (true) {
      size_t avail = buf_.size() - pos;
      if (avail < 10) break;
      const uint8_t* p = buf_.data() + pos;
      if (codec_ == Codec::MP3 && p[0] == 'I' && p[1] == 'D' && p[2] == '3') {
        long tag = id3TagSize(p, avail);
        if (tag < 0) break;  // more bytes needed
        if (tag > 0) {
          if ((size_t)tag > avail) break;
          pos += (size_t)tag;
          continue;
        }
      }
      FrameInfo f;
      bool ok = codec_ == Codec::MP3 ? parseMp3Header(p, avail, f) : parseAdtsHeader(p, avail, f);
      if (!ok || f.length <= 0) {
        ++pos;  // lost sync: look for the next frame header
        continue;
      }
      if ((size_t)f.length > avail) break;
      if (!decodeFrame(p, (size_t)f.length, f, out, err)) return false;
      pos += (size_t)f.length;
    }
    buf_.erase(buf_.begin(), buf_.begin() + (long)pos);
    if (buf_.size() > (1u << 20)) buf_.clear();
    return true;
  }

  void reset() override {
    buf_.clear();
    if (codec_ptr_) {
      AMediaCodec_flush(codec_ptr_);
      pts_ = 0;
    }
  }

  std::string formatName() const override {
    return formatName_.empty() ? (codec_ == Codec::MP3 ? "MP3" : "AAC") : formatName_;
  }

 private:
  bool startCodec(const FrameInfo& f, std::string& err) {
    closeCodec();
    const char* mime = codec_ == Codec::MP3 ? "audio/mpeg" : "audio/mp4a-latm";
    codec_ptr_ = AMediaCodec_createDecoderByType(mime);
    if (!codec_ptr_) {
      err = "this phone has no decoder for this format";
      return false;
    }
    AMediaFormat* fmt = AMediaFormat_new();
    AMediaFormat_setString(fmt, AMEDIAFORMAT_KEY_MIME, mime);
    AMediaFormat_setInt32(fmt, AMEDIAFORMAT_KEY_SAMPLE_RATE, f.sampleRate);
    AMediaFormat_setInt32(fmt, AMEDIAFORMAT_KEY_CHANNEL_COUNT, std::max(1, f.channels));
    if (codec_ == Codec::AAC) {
      AMediaFormat_setInt32(fmt, AMEDIAFORMAT_KEY_IS_ADTS, 1);
      uint8_t csd[2];
      int ot = f.aacObjectType > 0 ? f.aacObjectType : 2;
      int v = (ot << 11) | (f.aacRateIndex << 7) | (f.aacChannelConfig << 3);
      csd[0] = (uint8_t)(v >> 8);
      csd[1] = (uint8_t)(v & 0xff);
      AMediaFormat_setBuffer(fmt, "csd-0", csd, 2);
    }
    media_status_t st = AMediaCodec_configure(codec_ptr_, fmt, nullptr, nullptr, 0);
    AMediaFormat_delete(fmt);
    if (st != AMEDIA_OK || AMediaCodec_start(codec_ptr_) != AMEDIA_OK) {
      closeCodec();
      err = "the audio decoder couldn't start";
      return false;
    }
    inRate_ = f.sampleRate;
    inChannels_ = f.channels;
    outRate_ = f.sampleRate;
    outChannels_ = std::max(1, f.channels);
    pts_ = 0;
    return true;
  }

  void closeCodec() {
    if (codec_ptr_) {
      AMediaCodec_stop(codec_ptr_);
      AMediaCodec_delete(codec_ptr_);
    }
    codec_ptr_ = nullptr;
  }

  bool decodeFrame(const uint8_t* p, size_t n, const FrameInfo& f, const std::function<void(const PcmBlock&)>& out,
                   std::string& err) {
    if (!codec_ptr_ || f.sampleRate != inRate_ || f.channels != inChannels_) {
      if (!startCodec(f, err)) return false;
    }
    for (int tries = 0; tries < 50; ++tries) {
      ssize_t in = AMediaCodec_dequeueInputBuffer(codec_ptr_, tries == 0 ? 0 : 10000);
      if (in >= 0) {
        size_t cap = 0;
        uint8_t* dst = AMediaCodec_getInputBuffer(codec_ptr_, (size_t)in, &cap);
        size_t len = std::min(n, cap);
        if (dst) memcpy(dst, p, len);
        AMediaCodec_queueInputBuffer(codec_ptr_, (size_t)in, 0, len, pts_, 0);
        if (f.sampleRate > 0) pts_ += (int64_t)f.samples * 1000000 / f.sampleRate;
        drain(out, 0);
        return true;
      }
      drain(out, 0);
    }
    if (++errors_ % 20 == 1) logf("decoder: Android's decoder took no input; a frame was skipped");
    return true;
  }

  void drain(const std::function<void(const PcmBlock&)>& out, int64_t timeoutUs) {
    while (true) {
      AMediaCodecBufferInfo info;
      ssize_t o = AMediaCodec_dequeueOutputBuffer(codec_ptr_, &info, timeoutUs);
      if (o == AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED) {
        AMediaFormat* fmt = AMediaCodec_getOutputFormat(codec_ptr_);
        int32_t r = 0, c = 0;
        AMediaFormat_getInt32(fmt, AMEDIAFORMAT_KEY_SAMPLE_RATE, &r);
        AMediaFormat_getInt32(fmt, AMEDIAFORMAT_KEY_CHANNEL_COUNT, &c);
        int32_t enc = 2;
        if (!AMediaFormat_getInt32(fmt, "pcm-encoding", &enc)) enc = 2;
        AMediaFormat_delete(fmt);
        if (r > 0) outRate_ = r;
        if (c > 0) outChannels_ = c;
        floatOut_ = enc == 4;
        noteFormat();
        continue;
      }
      if (o == AMEDIACODEC_INFO_OUTPUT_BUFFERS_CHANGED) continue;
      if (o < 0) break;  // try again later
      size_t cap = 0;
      uint8_t* src = AMediaCodec_getOutputBuffer(codec_ptr_, (size_t)o, &cap);
      if (src && info.size > 0) emit(src + info.offset, (size_t)info.size, out);
      AMediaCodec_releaseOutputBuffer(codec_ptr_, (size_t)o, false);
    }
  }

  void emit(const uint8_t* src, size_t bytes, const std::function<void(const PcmBlock&)>& out) {
    int inCh = std::max(1, outChannels_);
    int ch = std::min(2, inCh);
    size_t sampleBytes = floatOut_ ? 4 : 2;
    int n = (int)(bytes / (sampleBytes * (size_t)inCh));
    if (n <= 0) return;
    pcm_.resize((size_t)n * (size_t)ch);
    for (int i = 0; i < n; ++i) {
      for (int c = 0; c < ch; ++c) {
        size_t idx = (size_t)i * (size_t)inCh + (size_t)c;
        float v;
        if (floatOut_) {
          memcpy(&v, src + idx * 4, 4);
        } else {
          int16_t s;
          memcpy(&s, src + idx * 2, 2);
          v = s / 32768.0f;
        }
        pcm_[(size_t)i * (size_t)ch + (size_t)c] = v;
      }
    }
    PcmBlock b;
    b.data = pcm_.data();
    b.frames = n;
    b.channels = ch;
    b.sampleRate = outRate_;
    out(b);
  }

  void noteFormat() {
    if (codec_ == Codec::MP3) {
      formatName_ = "MP3";
    } else if (inRate_ > 0 && outRate_ >= inRate_ * 2) {
      formatName_ = (inChannels_ <= 1 && outChannels_ >= 2) ? "HE-AAC v2" : "HE-AAC";
    } else {
      formatName_ = "AAC-LC";
    }
    logf("decoder: %s %d Hz %d ch", formatName_.c_str(), outRate_, outChannels_);
  }

  Codec codec_ = Codec::Unknown;
  AMediaCodec* codec_ptr_ = nullptr;
  std::vector<uint8_t> buf_;
  std::vector<float> pcm_;
  int64_t pts_ = 0;
  int inRate_ = 0, inChannels_ = 0, outRate_ = 0, outChannels_ = 0;
  bool floatOut_ = false;
  int errors_ = 0;
  std::string formatName_;
};

}  // namespace

std::unique_ptr<Decoder> platformCreateDecoder() { return std::unique_ptr<Decoder>(new AndroidDecoder()); }

// ------------------------------------------------------------------------------------------------
// Sound output: AAudio. When the output goes away (headphones unplugged, Bluetooth off) it opens again.
namespace {

class AndroidAudioOutput : public AudioOutput {
 public:
  ~AndroidAudioOutput() override { stop(); }

  bool start(Render render, std::string& err) override {
    std::lock_guard<std::mutex> lk(m_);
    render_ = std::move(render);
    stopping_ = false;
    return openLocked(err);
  }

  void stop() override {
    {
      std::lock_guard<std::mutex> lk(m_);
      stopping_ = true;
      closeLocked();
    }
    if (reopen_.joinable()) reopen_.join();
  }

  int sampleRate() const override { return rate_; }
  std::string deviceName() const override { return "Android sound output"; }

 private:
  bool openLocked(std::string& err) {
    AAudioStreamBuilder* b = nullptr;
    if (AAudio_createStreamBuilder(&b) != AAUDIO_OK) {
      err = "the phone's sound output couldn't start";
      return false;
    }
    AAudioStreamBuilder_setDirection(b, AAUDIO_DIRECTION_OUTPUT);
    AAudioStreamBuilder_setFormat(b, AAUDIO_FORMAT_PCM_FLOAT);
    AAudioStreamBuilder_setChannelCount(b, 2);
    if (rate_ > 0) AAudioStreamBuilder_setSampleRate(b, rate_);  // the same rate after a reopen
    AAudioStreamBuilder_setSharingMode(b, AAUDIO_SHARING_MODE_SHARED);
    AAudioStreamBuilder_setPerformanceMode(b, AAUDIO_PERFORMANCE_MODE_POWER_SAVING);
    if (__builtin_available(android 28, *)) {
      AAudioStreamBuilder_setUsage(b, AAUDIO_USAGE_MEDIA);
      AAudioStreamBuilder_setContentType(b, AAUDIO_CONTENT_TYPE_MUSIC);
    }
    AAudioStreamBuilder_setDataCallback(b, &AndroidAudioOutput::dataCb, this);
    AAudioStreamBuilder_setErrorCallback(b, &AndroidAudioOutput::errorCb, this);
    aaudio_result_t r = AAudioStreamBuilder_openStream(b, &stream_);
    AAudioStreamBuilder_delete(b);
    if (r != AAUDIO_OK || !stream_) {
      stream_ = nullptr;
      err = std::string("the phone's sound output couldn't start: ") + AAudio_convertResultToText(r);
      return false;
    }
    rate_ = AAudioStream_getSampleRate(stream_);
    if (AAudioStream_requestStart(stream_) != AAUDIO_OK) {
      closeLocked();
      err = "the phone's sound output couldn't start";
      return false;
    }
    logf("audio: AAudio %d Hz", rate_);
    return true;
  }

  void closeLocked() {
    if (stream_) {
      AAudioStream_requestStop(stream_);
      AAudioStream_close(stream_);
    }
    stream_ = nullptr;
  }

  static aaudio_data_callback_result_t dataCb(AAudioStream*, void* user, void* audio, int32_t frames) {
    auto* self = (AndroidAudioOutput*)user;
    if (self->render_) {
      self->render_((float*)audio, frames);
    } else {
      memset(audio, 0, (size_t)frames * 2 * sizeof(float));
    }
    return AAUDIO_CALLBACK_RESULT_CONTINUE;
  }

  // Called on an AAudio thread: the stream must be reopened on another thread.
  static void errorCb(AAudioStream*, void* user, aaudio_result_t error) {
    auto* self = (AndroidAudioOutput*)user;
    if (error != AAUDIO_ERROR_DISCONNECTED) return;
    std::lock_guard<std::mutex> lk(self->m_);
    if (self->stopping_ || self->reopening_) return;
    self->reopening_ = true;
    if (self->reopen_.joinable()) self->reopen_.detach();
    self->reopen_ = std::thread([self] {
      std::lock_guard<std::mutex> lk2(self->m_);
      self->closeLocked();
      if (!self->stopping_) {
        std::string err;
        if (!self->openLocked(err)) logf("audio: reopening failed: %s", err.c_str());
      }
      self->reopening_ = false;
    });
  }

  std::mutex m_;
  Render render_;
  AAudioStream* stream_ = nullptr;
  int rate_ = 0;
  bool stopping_ = false;
  bool reopening_ = false;
  std::thread reopen_;
};

}  // namespace

std::unique_ptr<AudioOutput> platformCreateAudioOutput() {
  return std::unique_ptr<AudioOutput>(new AndroidAudioOutput());
}

// ------------------------------------------------------------------------------------------------
// AAC-LC encoder for .m4a recordings: Android's own encoder, 16-bit input, raw AAC frames out.
namespace {

class AndroidAacEncoder : public AacEncoder {
 public:
  ~AndroidAacEncoder() override { close(); }

  bool open(int rate, int channels, int kbps, std::string& err) override {
    close();
    codec_ = AMediaCodec_createEncoderByType("audio/mp4a-latm");
    if (!codec_) {
      err = "this phone has no AAC encoder";
      return false;
    }
    AMediaFormat* fmt = AMediaFormat_new();
    AMediaFormat_setString(fmt, AMEDIAFORMAT_KEY_MIME, "audio/mp4a-latm");
    AMediaFormat_setInt32(fmt, AMEDIAFORMAT_KEY_SAMPLE_RATE, rate);
    AMediaFormat_setInt32(fmt, AMEDIAFORMAT_KEY_CHANNEL_COUNT, channels);
    AMediaFormat_setInt32(fmt, AMEDIAFORMAT_KEY_BIT_RATE, kbps * 1000);
    AMediaFormat_setInt32(fmt, AMEDIAFORMAT_KEY_AAC_PROFILE, 2);  // AAC-LC
    AMediaFormat_setInt32(fmt, AMEDIAFORMAT_KEY_MAX_INPUT_SIZE, 1 << 16);
    media_status_t st = AMediaCodec_configure(codec_, fmt, nullptr, nullptr, AMEDIACODEC_CONFIGURE_FLAG_ENCODE);
    AMediaFormat_delete(fmt);
    if (st != AMEDIA_OK || AMediaCodec_start(codec_) != AMEDIA_OK) {
      close();
      err = "the phone's AAC encoder couldn't start";
      return false;
    }
    rate_ = rate;
    channels_ = channels;
    samples_ = 0;
    return true;
  }

  bool encode(const float* pcm, int frames, const Out& out, std::string& err) override {
    if (!codec_) {
      err = "encoder not open";
      return false;
    }
    size_t total = (size_t)frames * (size_t)channels_;
    size_t done = 0;
    while (done < total) {
      ssize_t in = AMediaCodec_dequeueInputBuffer(codec_, 10000);
      if (in < 0) {
        drain(out, false);
        continue;
      }
      size_t cap = 0;
      uint8_t* dst = AMediaCodec_getInputBuffer(codec_, (size_t)in, &cap);
      size_t n = std::min(total - done, cap / 2);
      n -= n % (size_t)channels_;
      for (size_t i = 0; i < n; ++i) {
        float v = std::max(-1.0f, std::min(1.0f, pcm[done + i]));
        int16_t s = (int16_t)(v * 32767.0f);
        memcpy(dst + i * 2, &s, 2);
      }
      int64_t pts = samples_ * 1000000 / rate_;
      AMediaCodec_queueInputBuffer(codec_, (size_t)in, 0, n * 2, pts, 0);
      samples_ += (int64_t)(n / (size_t)channels_);
      done += n;
      drain(out, false);
    }
    return true;
  }

  bool finish(const Out& out, std::string& err) override {
    if (!codec_) return true;
    for (int tries = 0; tries < 100; ++tries) {
      ssize_t in = AMediaCodec_dequeueInputBuffer(codec_, 10000);
      if (in >= 0) {
        AMediaCodec_queueInputBuffer(codec_, (size_t)in, 0, 0, samples_ * 1000000 / rate_,
                                     AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM);
        break;
      }
      drain(out, false);
    }
    drain(out, true);
    close();
    return true;
  }

 private:
  void drain(const Out& out, bool toEnd) {
    for (int idle = 0; idle < (toEnd ? 200 : 1);) {
      AMediaCodecBufferInfo info;
      ssize_t o = AMediaCodec_dequeueOutputBuffer(codec_, &info, toEnd ? 10000 : 0);
      if (o < 0) {
        if (o == AMEDIACODEC_INFO_TRY_AGAIN_LATER) ++idle;
        continue;
      }
      size_t cap = 0;
      uint8_t* src = AMediaCodec_getOutputBuffer(codec_, (size_t)o, &cap);
      bool config = (info.flags & AMEDIACODEC_BUFFER_FLAG_CODEC_CONFIG) != 0;
      if (src && info.size > 0 && !config) out(src + info.offset, (size_t)info.size);
      AMediaCodec_releaseOutputBuffer(codec_, (size_t)o, false);
      if (info.flags & AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM) return;
    }
  }

  void close() {
    if (codec_) {
      AMediaCodec_stop(codec_);
      AMediaCodec_delete(codec_);
    }
    codec_ = nullptr;
  }

  AMediaCodec* codec_ = nullptr;
  int rate_ = 48000, channels_ = 2;
  int64_t samples_ = 0;
};

}  // namespace

std::unique_ptr<AacEncoder> platformCreateAacEncoder() {
  return std::unique_ptr<AacEncoder>(new AndroidAacEncoder());
}

}  // namespace wd
