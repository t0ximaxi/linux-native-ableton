// MP3 and M4A (AAC, ALAC) files for Max in Live 12 and Live 11.
//
// Max reads audio files through one juce::AudioFormatManager (libMaxPlugLib.so, JUCE 7.0.10):
// jsoundfile_initformats() makes it on the first sound file, calls registerBasicFormats() and
// adds Cycling's raw format, then maps every format to a Max file type of kind "audiofile"
// (max-fileformats.txt, which already lists .mp3 "Mp3 " and .m4a "M4a "). Windows Max gets MP3
// and M4A from JUCE's Windows Media format, macOS from Core Audio; the Linux build has only WAV,
// AIFF, FLAC and Ogg Vorbis, so buffer~, polybuffer~, sfplay~ and devices such as Granulator III
// reject MP3 and M4A files ("cannot open parser for this file").
//
// This adds two formats, "MP3 file" (.mp3) and "M4A file" (.m4a), decoded with the FFmpeg that Live
// itself links (Live 12: 5.0, Live 11: 4.2; both have mp3float, aac and alac).
// A reader decodes the whole file when it is opened (exact length, gapless, random access; Max
// reads whole files into its buffers anyway): in memory up to 256 MB of samples, beyond that in
// an unlinked file in the cache folder. The formats are JUCE objects made from Max's own
// exported parts: juce::AudioFormat's and juce::AudioFormatReader's constructors and vtables
// (with Cycling's extra slots) are copied and the slots that differ are replaced; no JUCE code.
//
// When: as libMaxPlugLib.so is loaded (maxloads.cpp), its call to registerBasicFormats() is redirected,
// before Max can read a file. If the runtime was there before (then seen by maxloads.cpp's timer),
// a format list Max has already made gets the two formats added as jsoundfile_initformats() adds
// them. For the Max runtimes in kMaxBuilds below.
//
// Live 11 (Max 8.5.8, JUCE 5.4.3, FFmpeg 4.2): JUCE's own MP3 reader is in Max's list. It skips no
// encoder delay (files start 1105 frames late and end long), reads MPEG-2 and 2.5 files (22, 24,
// 16, 11, 12 and 8 kHz) at twice their length, and plays other data in a .mp3 file as noise; ours
// takes its place in the list, and M4A is added. LIVE_MAX_MP3=0 turns it off.
#include "livebuild.h"
#include <algorithm>
#include <cerrno>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <elf.h>
#include <fcntl.h>
#include <link.h>
#include <mutex>
#include <string>
#include <sys/mman.h>
#include <unistd.h>
#include <vector>

void startMaxLoads();                                // maxloads.cpp
uintptr_t *maxPltSlot(const link_map *lm, const char *symbol); // maxloads.cpp
bool maxWriteSlot(uintptr_t *slot, uintptr_t value);           // maxloads.cpp

namespace {

void trace(const char *fmt, ...)
{
    const char *path = getenv("MENUFIX_DEBUG");
    if (!path)
        return;
    if (FILE *f = fopen(path, "a")) {
        va_list ap;
        va_start(ap, fmt);
        fputs("maxaudio: ", f);
        vfprintf(f, fmt, ap);
        va_end(ap);
        fclose(f);
    }
}

// ---- FFmpeg as Live links it -------------------------------------------------------------
// Live 12: FFmpeg 5.0 (libavformat 59.16.100, libavcodec 59.18.100, libavutil 57.17.100);
// Live 11: FFmpeg 4.2 (58.29.100, 58.54.100, 56.31.100). Offsets of the public fields used, from
// the 5.0.3 and 4.2.10 headers; FFmpeg keeps them within a major version. Those that are the same
// in both are constants; AVInputFormat::name is at 0 in both.
constexpr size_t kFmtIformat = 8, kFmtPb = 32, kFmtNbStreams = 44, kFmtStreams = 48; // AVFormatContext
constexpr size_t kStreamCodecpar = 208;                               // AVStream
constexpr size_t kFrameData = 96, kFrameNbSamples = 112, kFrameFormat = 116; // AVFrame
struct Layout {
    size_t streamTimeBase, streamDuration;          // AVStream
    size_t ctxSampleRate, ctxChannels, ctxPktTimebase; // AVCodecContext
    size_t frameChannels;                            // AVFrame
};
constexpr Layout kFfmpeg5 = {16, 32, 352, 356, 724, 380}, kFfmpeg42 = {24, 40, 400, 404, 884, 444};
const Layout *lay = &kFfmpeg5;
constexpr size_t kPacketStreamIndex = 36;                             // AVPacket
constexpr size_t kIoBuffer = 8;                                       // AVIOContext::buffer
constexpr int kMediaAudio = 1, kSeekSize = 0x10000, kSeekForce = 0x20000;
constexpr int kErrorEof = -541478725, kErrorAgain = -EAGAIN;          // AVERROR_EOF, AVERROR(EAGAIN)
constexpr int kSideSkipSamples = 11;                                  // AV_PKT_DATA_SKIP_SAMPLES
// Demuxers a file may be read with (mov is the MP4/M4A one; mp3 also reads MP1/MP2).
constexpr const char *kFormatWhitelist = "mp3,mov,aac,wav,w64,flac,ogg,aiff";
enum SampleFormat { U8, S16, S32, FLT, DBL, U8P, S16P, S32P, FLTP, DBLP, S64, S64P };

template <typename T> T &at(void *p, size_t offset)
{
    return *reinterpret_cast<T *>(static_cast<char *>(p) + offset);
}

struct Ffmpeg {
    unsigned (*avformatVersion)();
    unsigned (*avcodecVersion)();
    unsigned (*avutilVersion)();
    void *(*avMalloc)(size_t);
    void (*avFreep)(void *);
    void *(*avioAllocContext)(unsigned char *, int, int, void *, int (*)(void *, uint8_t *, int),
                              int (*)(void *, uint8_t *, int), int64_t (*)(void *, int64_t, int));
    void (*avioContextFree)(void **);
    void *(*avformatAllocContext)();
    int (*avformatOpenInput)(void **, const char *, void *, void **);
    int (*avformatFindStreamInfo)(void *, void **);
    int (*avFindBestStream)(void *, int, int, int, const void **, int);
    void (*avformatCloseInput)(void **);
    void *(*avcodecAllocContext3)(const void *);
    int (*avcodecParametersToContext)(void *, const void *);
    int (*avcodecOpen2)(void *, const void *, void **);
    void (*avcodecFreeContext)(void **);
    int (*avcodecSendPacket)(void *, const void *);
    int (*avcodecReceiveFrame)(void *, void *);
    void *(*avPacketAlloc)();
    void (*avPacketFree)(void **);
    void (*avPacketUnref)(void *);
    uint8_t *(*avPacketGetSideData)(const void *, int, size_t *); // 4.2: int *size (the low half of a zeroed size_t)
    int (*avReadFrame)(void *, void *);
    void *(*avFrameAlloc)();
    void (*avFrameFree)(void **);
    int (*avDictSet)(void **, const char *, const char *, int);
    void (*avDictFree)(void **);
    bool ok = false;
};
Ffmpeg ff;

template <typename F> bool bind(F &f, const char *name)
{
    f = reinterpret_cast<F>(dlsym(RTLD_DEFAULT, name));
    return f != nullptr;
}

bool loadFfmpeg()
{
    bool all = bind(ff.avformatVersion, "avformat_version") && bind(ff.avcodecVersion, "avcodec_version")
               && bind(ff.avutilVersion, "avutil_version");
    if (!all) {
        trace("FFmpeg not in Live, off\n");
        return false;
    }
    const unsigned f = ff.avformatVersion(), c = ff.avcodecVersion(), u = ff.avutilVersion();
    if (f >> 16 == 59 && c >> 16 == 59 && u >> 16 == 57) {
        lay = &kFfmpeg5;
    } else if (f >> 16 == 58 && c >> 16 == 58 && u >> 16 == 56) {
        lay = &kFfmpeg42;
    } else {
        trace("FFmpeg %u.%u/%u.%u/%u.%u is not Live's (59/59/57 or 58/58/56), off\n", f >> 16, (f >> 8) & 255,
              c >> 16, (c >> 8) & 255, u >> 16, (u >> 8) & 255);
        return false;
    }
    all = bind(ff.avMalloc, "av_malloc") && bind(ff.avFreep, "av_freep") && bind(ff.avioAllocContext, "avio_alloc_context")
          && bind(ff.avioContextFree, "avio_context_free") && bind(ff.avformatAllocContext, "avformat_alloc_context")
          && bind(ff.avformatOpenInput, "avformat_open_input") && bind(ff.avformatFindStreamInfo, "avformat_find_stream_info")
          && bind(ff.avFindBestStream, "av_find_best_stream") && bind(ff.avformatCloseInput, "avformat_close_input")
          && bind(ff.avcodecAllocContext3, "avcodec_alloc_context3")
          && bind(ff.avcodecParametersToContext, "avcodec_parameters_to_context")
          && bind(ff.avcodecOpen2, "avcodec_open2") && bind(ff.avcodecFreeContext, "avcodec_free_context")
          && bind(ff.avcodecSendPacket, "avcodec_send_packet") && bind(ff.avcodecReceiveFrame, "avcodec_receive_frame")
          && bind(ff.avPacketAlloc, "av_packet_alloc") && bind(ff.avPacketFree, "av_packet_free")
          && bind(ff.avPacketUnref, "av_packet_unref")
          && bind(ff.avPacketGetSideData, "av_packet_get_side_data") && bind(ff.avReadFrame, "av_read_frame")
          && bind(ff.avFrameAlloc, "av_frame_alloc") && bind(ff.avFrameFree, "av_frame_free")
          && bind(ff.avDictSet, "av_dict_set") && bind(ff.avDictFree, "av_dict_free");
    if (!all)
        trace("FFmpeg function missing, off\n");
    return ff.ok = all;
}

// ---- decoded samples ----------------------------------------------------------------------
// Interleaved float frames; in memory up to kRamLimit bytes, then in an unlinked file.
class Samples
{
public:
    explicit Samples(int channels) : channels(channels) {}
    ~Samples()
    {
        if (fd >= 0)
            close(fd);
    }
    int64_t frames() const { return count; }
    void truncate(int64_t frames)
    {
        if (frames < count) {
            count = frames;
            if (fd < 0)
                ram.resize(size_t(frames) * size_t(channels));
        }
    }

    bool append(const float *p, size_t n)
    {
        const size_t values = n * size_t(channels);
        if (fd < 0 && (ram.size() + values) * sizeof(float) > kRamLimit)
            toFile();
        if (fd < 0) {
            ram.insert(ram.end(), p, p + values);
        } else if (!writeAll(p, values * sizeof(float), count * channels * int64_t(sizeof(float)))) {
            return false;
        }
        count += int64_t(n);
        return true;
    }

    // JUCE's readSamples for float data: dest[i] + offset, n frames from `start`; zeros outside.
    void read(float *const *dest, int numDest, int offset, int64_t start, int n) const
    {
        float chunk[4096];
        const int perChunk = std::max(1, int(sizeof chunk / sizeof *chunk) / channels);
        for (int done = 0; done < n;) {
            const int64_t pos = start + done;
            int len = n - done;
            if (pos < 0 || pos >= count) { // silence up to the next readable frame
                if (pos < 0)
                    len = int(std::min<int64_t>(len, -pos));
                for (int c = 0; c < numDest; ++c)
                    if (dest[c])
                        memset(dest[c] + offset + done, 0, size_t(len) * sizeof(float));
                done += len;
                continue;
            }
            len = int(std::min<int64_t>(len, count - pos));
            const float *src;
            if (fd < 0) {
                src = ram.data() + pos * channels;
            } else {
                len = std::min(len, perChunk);
                const size_t bytes = size_t(len) * size_t(channels) * sizeof(float);
                if (pread(fd, chunk, bytes, off_t(pos * channels * int64_t(sizeof(float)))) != ssize_t(bytes))
                    memset(chunk, 0, bytes);
                src = chunk;
            }
            for (int c = 0; c < numDest; ++c) {
                if (!dest[c])
                    continue;
                float *d = dest[c] + offset + done;
                if (c >= channels) {
                    memset(d, 0, size_t(len) * sizeof(float));
                    continue;
                }
                for (int i = 0; i < len; ++i)
                    d[i] = src[size_t(i) * size_t(channels) + size_t(c)];
            }
            done += len;
        }
    }

private:
    static constexpr size_t kRamLimit = size_t(256) << 20;

    bool writeAll(const void *p, size_t bytes, int64_t where)
    {
        const char *c = static_cast<const char *>(p);
        while (bytes) {
            const ssize_t w = pwrite(fd, c, bytes, off_t(where));
            if (w <= 0)
                return false;
            c += w, bytes -= size_t(w), where += w;
        }
        return true;
    }

    void toFile()
    {
        std::string dir;
        if (const char *x = getenv("XDG_CACHE_HOME"); x && *x == '/')
            dir = x;
        else if (const char *h = getenv("HOME"); h && *h == '/')
            dir = std::string(h) + "/.cache";
        else
            return; // stays in memory
        int f = open(dir.c_str(), O_TMPFILE | O_RDWR | O_CLOEXEC, 0600);
        if (f < 0) {
            std::string path = dir + "/live-max-audio-XXXXXX";
            f = mkostemp(&path[0], O_CLOEXEC);
            if (f >= 0)
                unlink(path.c_str());
        }
        if (f < 0)
            return;
        fd = f;
        if (!writeAll(ram.data(), ram.size() * sizeof(float), 0)) {
            close(fd), fd = -1; // stays in memory
            return;
        }
        trace("large file: samples go to a temporary file\n");
        std::vector<float>().swap(ram);
    }

    int channels;
    int64_t count = 0;
    std::vector<float> ram;
    int fd = -1;
};

// ---- JUCE objects of libMaxPlugLib.so ------------------------------------------------------
template <typename R, typename... A> R vcall(void *object, int slot, A... a)
{
    void **vtable = *static_cast<void ***>(object);
    return reinterpret_cast<R (*)(void *, A...)>(vtable[slot])(object, a...);
}

// juce::InputStream slots (FileInputStream's vtable): 1 deleting destructor, 2 getTotalLength,
// 4 read, 22 getPosition, 23 setPosition.
int ioRead(void *stream, uint8_t *buf, int size)
{
    const int n = vcall<int>(stream, 4, static_cast<void *>(buf), size);
    return n > 0 ? n : kErrorEof;
}

int64_t ioSeek(void *stream, int64_t offset, int whence)
{
    if (whence & kSeekSize)
        return vcall<int64_t>(stream, 2);
    whence &= ~kSeekForce;
    int64_t to = offset;
    if (whence == SEEK_CUR)
        to += vcall<int64_t>(stream, 22);
    else if (whence == SEEK_END) {
        const int64_t total = vcall<int64_t>(stream, 2);
        if (total < 0)
            return -1;
        to += total;
    } else if (whence != SEEK_SET)
        return -1;
    return vcall<bool>(stream, 23, to) ? to : -1;
}

// False when the samples could not be kept (the temporary file's disk is full).
bool appendFrame(Samples &out, void *frame, int channels, std::vector<float> &tmp)
{
    const int n = at<int>(frame, kFrameNbSamples), format = at<int>(frame, kFrameFormat);
    int fch = at<int>(frame, lay->frameChannels);
    if (fch <= 0)
        fch = channels;
    uint8_t **data = at<uint8_t **>(frame, kFrameData);
    if (n <= 0 || !data)
        return true;
    tmp.assign(size_t(n) * size_t(channels), 0.0f);
    const bool planar = format >= U8P && format <= DBLP ? true : format == S64P;
    // A stream that changes its channel count (MP3 files joined together, a mono/stereo switch): a
    // mono frame goes to every channel, a frame with more channels into a mono stream as their mean
    // (as FFmpeg's resampler does); otherwise channel by channel, missing ones silent.
    const bool spread = fch == 1 && channels > 1, mix = channels == 1 && fch > 1;
    const int used = mix ? fch : std::min(channels, fch);
    for (int c = 0; c < used; ++c) {
        for (int i = 0; i < n; ++i) {
            const uint8_t *base = planar ? data[c] : data[0];
            const size_t k = planar ? size_t(i) : size_t(i) * size_t(fch) + size_t(c);
            float v = 0;
            switch (format) {
            case U8: case U8P: v = (float(base[k]) - 128.0f) / 128.0f; break;
            case S16: case S16P: v = float(reinterpret_cast<const int16_t *>(base)[k]) / 32768.0f; break;
            case S32: case S32P: v = float(double(reinterpret_cast<const int32_t *>(base)[k]) / 2147483648.0); break;
            case FLT: case FLTP: v = reinterpret_cast<const float *>(base)[k]; break;
            case DBL: case DBLP: v = float(reinterpret_cast<const double *>(base)[k]); break;
            case S64: case S64P: v = float(double(reinterpret_cast<const int64_t *>(base)[k]) / 9223372036854775808.0); break;
            default: break;
            }
            float *to = &tmp[size_t(i) * size_t(channels)];
            if (spread)
                std::fill(to, to + channels, v);
            else if (mix)
                *to += v / float(fch);
            else
                to[c] = v;
        }
    }
    return out.append(tmp.data(), size_t(n));
}

// The whole stream decoded, or nullptr.
Samples *decode(void *stream, double &sampleRate, int &channels)
{
    vcall<bool>(stream, 23, int64_t(0));
    constexpr int kBuffer = 1 << 16;
    auto *buffer = static_cast<unsigned char *>(ff.avMalloc(kBuffer));
    void *io = buffer ? ff.avioAllocContext(buffer, kBuffer, 0, stream, ioRead, nullptr, ioSeek) : nullptr;
    void *fmt = io ? ff.avformatAllocContext() : nullptr;
    void *ctx = nullptr, *packet = nullptr, *frame = nullptr;
    Samples *out = nullptr;
    bool opened = false;
    auto cleanup = [&](const char *why) {
        if (why)
            trace("%s\n", why);
        if (frame)
            ff.avFrameFree(&frame);
        if (packet)
            ff.avPacketFree(&packet);
        if (ctx)
            ff.avcodecFreeContext(&ctx);
        if (opened)
            ff.avformatCloseInput(&fmt);
        if (io) {
            ff.avFreep(&at<unsigned char *>(io, kIoBuffer)); // AVIOContext::buffer (may have been replaced)
            ff.avioContextFree(&io);
        } else if (buffer) {
            ff.avFreep(&buffer);
        }
    };
    if (!fmt) {
        cleanup("no memory");
        return nullptr;
    }
    at<void *>(fmt, kFmtPb) = io;
    // Plain audio containers only. FFmpeg recognises formats by their content, and some open other
    // files or URLs: an HLS playlist or an ffconcat list named .mp3 made Live 11's FFmpeg read local
    // files and send HTTP requests, and Live 12's read a file next to it. The list is checked as soon
    // as the format is recognised, before it reads anything more.
    void *options = nullptr;
    ff.avDictSet(&options, "format_whitelist", kFormatWhitelist, 0);
    const int opened0 = ff.avformatOpenInput(&fmt, "", nullptr, &options); // frees fmt on failure
    ff.avDictFree(&options);
    if (opened0 < 0) {
        cleanup("not a file FFmpeg reads");
        return nullptr;
    }
    opened = true;
    const void *codec = nullptr;
    if (ff.avformatFindStreamInfo(fmt, nullptr) < 0) {
        cleanup("no stream info");
        return nullptr;
    }
    const int index = ff.avFindBestStream(fmt, kMediaAudio, -1, -1, &codec, 0);
    if (index < 0 || !codec) {
        cleanup("no audio stream or decoder");
        return nullptr;
    }
    void *st = at<void **>(fmt, kFmtStreams)[index];
    ctx = ff.avcodecAllocContext3(codec);
    if (!ctx || ff.avcodecParametersToContext(ctx, at<void *>(st, kStreamCodecpar)) < 0) {
        cleanup("no decoder context");
        return nullptr;
    }
    at<int64_t>(ctx, lay->ctxPktTimebase) = at<int64_t>(st, lay->streamTimeBase); // AVRational, 8 bytes
    if (ff.avcodecOpen2(ctx, codec, nullptr) < 0) {
        cleanup("decoder does not open");
        return nullptr;
    }
    sampleRate = at<int>(ctx, lay->ctxSampleRate);
    channels = at<int>(ctx, lay->ctxChannels);
    packet = ff.avPacketAlloc();
    frame = ff.avFrameAlloc();
    if (sampleRate <= 0 || channels <= 0 || channels > 64 || !packet || !frame) {
        cleanup("no sample rate or channels");
        return nullptr;
    }
    out = new Samples(channels);
    std::vector<float> tmp;
    bool lost = false; // samples not kept: the file is refused rather than cut short
    auto drain = [&] {
        while (!lost && ff.avcodecReceiveFrame(ctx, frame) == 0)
            lost = !appendFrame(*out, frame, channels, tmp);
    };
    int errors = 0;
    bool primingDropped = false; // the container said how much priming to drop (edit list, LAME tag)
    while (!lost && ff.avReadFrame(fmt, packet) >= 0) {
        if (at<int>(packet, kPacketStreamIndex) == index) {
            size_t size = 0;
            const uint8_t *skip = ff.avPacketGetSideData(packet, kSideSkipSamples, &size);
            uint32_t start = 0;
            if (skip && size >= 4 && (memcpy(&start, skip, 4), start > 0))
                primingDropped = true;
            const int r = ff.avcodecSendPacket(ctx, packet);
            if (r < 0 && r != kErrorAgain)
                ++errors; // a damaged frame: go on, as players do
            drain();
        }
        ff.avPacketUnref(packet);
    }
    ff.avcodecSendPacket(ctx, nullptr);
    drain();
    if (lost) {
        cleanup("could not keep the decoded samples (no space for the temporary file)");
        delete out;
        return nullptr;
    }
    if (errors)
        trace("%d damaged packets skipped\n", errors);
    // MP4: FFmpeg 5.0 drops the encoder's priming (edit list) but not its padding at the end; the
    // stream's duration is the edit list's. Cut to it when the difference is padding (< 2 frames).
    // Without an edit list (faac, fragmented files) the priming stays at the start and the duration
    // may leave it out: nothing is cut then, as FFmpeg and players without gapless data do.
    const void *iformat = at<void *>(fmt, kFmtIformat);
    const char *container = iformat ? at<const char *>(const_cast<void *>(iformat), 0) : nullptr;
    const int64_t duration = at<int64_t>(st, lay->streamDuration);
    const int tbNum = at<int>(st, lay->streamTimeBase), tbDen = at<int>(st, lay->streamTimeBase + 4);
    if (primingDropped && container && !strncmp(container, "mov,", 4) && duration > 0 && tbNum > 0 && tbDen > 0) {
        const int64_t expected = int64_t((__int128(duration) * tbNum * int64_t(sampleRate) + tbDen / 2) / tbDen);
        if (expected > 0 && expected < out->frames() && out->frames() - expected <= 8192) {
            trace("MP4 end padding: %lld frames cut\n", (long long)(out->frames() - expected));
            out->truncate(expected);
        }
    }
    cleanup(nullptr);
    if (!out->frames()) {
        delete out;
        trace("no samples decoded\n");
        return nullptr;
    }
    return out;
}

// juce::AudioFormatReader as Max 9.1.5 has it: 0x78 bytes; sampleRate at 8, bitsPerSample 0x10,
// lengthInSamples 0x18, numChannels 0x20, usesFloatingPointData 0x24, input 0x50. Ours adds the
// samples at 0x78. Vtable slots: 0 destructor, 1 deleting destructor, 6 readSamples.
constexpr size_t kReaderSize = 0x78, kReaderSamples = 0x78;
// juce::AudioFormat: 0x20 bytes, formatName at 8. Slots: 8 isCompressed, 12 createReaderFor,
// 15 createWriterFor (the one with a channel count).
constexpr size_t kFormatSize = 0x20, kFormatName = 8;
constexpr int kFormatSlots = 17, kReaderSlots = 9;

struct Max {
    void *handle = nullptr;
    uintptr_t base = 0;
    void (*registerBasic)(void *) = nullptr;
    void (*registerFormat)(void *, void *, bool) = nullptr;
    void (*formatCtor)(void *, const char *, const char *) = nullptr; // AudioFormat(StringRef, StringRef)
    void (*readerCtor)(void *, void *, const void *) = nullptr;       // AudioFormatReader(InputStream*, const String&)
    void (*readerDtor)(void *) = nullptr;
    void *(*gensym)(const char *) = nullptr;
    unsigned (*suffixToType)(void *) = nullptr;
    void (*hashtabStoreFlags)(void *, void *, void *, long) = nullptr;
    void *managerAt = nullptr;   // jsoundfile's manager: a pointer to it (Max 9) or the object (Max 8)
    bool managerIsPointer = true;
    void **byName = nullptr, **byType = nullptr; // jsoundfile's tables: format name -> type, type -> format
    void *juceMp3Vtable = nullptr; // juce::MP3AudioFormat's (Max 8 has one): ours takes its place
    void *formatVtable[2 + kFormatSlots] = {};
    void *readerVtable[2 + kReaderSlots] = {};
} mx;

void readerDestroy(void *self)
{
    delete at<Samples *>(self, kReaderSamples);
    at<Samples *>(self, kReaderSamples) = nullptr;
    mx.readerDtor(self); // deletes the input stream
}
void readerDelete(void *self)
{
    readerDestroy(self);
    ::operator delete(self);
}
bool readerReadSamples(void *self, int *const *dest, int numDest, int offset, int64_t start, int n)
{
    if (const Samples *s = at<Samples *>(self, kReaderSamples))
        s->read(reinterpret_cast<float *const *>(dest), numDest, offset, start, n);
    return true;
}

bool formatIsCompressed(void *)
{
    return true;
}
void *formatCreateWriter(void *, void *, double, unsigned, int, const void *, int)
{
    return nullptr; // reading only
}
void *formatCreateReader(void *self, void *stream, bool deleteStreamIfOpeningFails)
{
    if (!stream)
        return nullptr;
    double rate = 0;
    int channels = 0;
    Samples *s = decode(stream, rate, channels);
    if (!s) {
        if (deleteStreamIfOpeningFails)
            vcall<void>(stream, 1);
        return nullptr;
    }
    void *r = ::operator new(kReaderSize + sizeof(Samples *));
    mx.readerCtor(r, stream, static_cast<char *>(self) + kFormatName);
    *static_cast<void **>(r) = mx.readerVtable + 2;
    at<double>(r, 8) = rate;
    at<unsigned>(r, 0x10) = 32;
    at<int64_t>(r, 0x18) = s->frames();
    at<unsigned>(r, 0x20) = unsigned(channels);
    at<bool>(r, 0x24) = true;
    at<Samples *>(r, kReaderSamples) = s;
    trace("opened: %d channels, %d Hz, %lld frames\n", channels, int(rate), (long long)s->frames());
    return r;
}

struct NewFormat {
    const char *name, *extensions, *suffix;
};
const NewFormat kFormats[] = {{"MP3 file", ".mp3", ".mp3"}, {"M4A file", ".m4a", ".m4a"}};

void *makeFormat(const NewFormat &f)
{
    void *object = ::operator new(kFormatSize);
    mx.formatCtor(object, f.name, f.extensions);
    *static_cast<void **>(object) = mx.formatVtable + 2;
    return object;
}

void *manager()
{
    return mx.managerIsPointer ? *static_cast<void **>(mx.managerAt) : mx.managerAt;
}

// True when jsoundfile_initformats() has made Max's type tables.
bool listMade()
{
    return *mx.byName && *mx.byType;
}

// juce::AudioFormatManager: OwnedArray<AudioFormat> knownFormats first (elements, allocated, used).
// Puts `format` in place of JUCE's own MP3 format (Max 8); false when there is none. The old object
// is left alone: Max may still hold it.
bool replaceJuceMp3(void *manager, void *format)
{
    if (!mx.juceMp3Vtable)
        return false;
    void **formats = at<void **>(manager, 0);
    const int count = at<int>(manager, 0xc);
    for (int i = 0; formats && i < count; ++i)
        if (formats[i] && *static_cast<void **>(formats[i]) == mx.juceMp3Vtable) {
            formats[i] = format;
            return true;
        }
    return false;
}

// Ours into the manager's list (MP3 in place of JUCE's, when there is one); when Max has already
// made its tables, mapped as jsoundfile_initformats() maps a format.
void addFormats(void *manager)
{
    const bool made = listMade();
    for (const NewFormat &f : kFormats) {
        void *format = makeFormat(f);
        if (!strcmp(f.suffix, ".mp3") && replaceJuceMp3(manager, format))
            trace("JUCE's MP3 format replaced\n");
        else
            mx.registerFormat(manager, format, false);
        if (!made)
            continue;
        const unsigned type = mx.suffixToType(mx.gensym(f.suffix));
        if (!type) {
            trace("%s: no Max file type, not mapped\n", f.name);
            continue;
        }
        mx.hashtabStoreFlags(*mx.byName, mx.gensym(f.name), reinterpret_cast<void *>(uintptr_t(type)), 1);
        mx.hashtabStoreFlags(*mx.byType, reinterpret_cast<void *>(uintptr_t(type)), format, 1);
    }
    trace(made ? "MP3 and M4A formats added to Max's list\n" : "MP3 and M4A formats registered\n");
}

// In place of registerBasicFormats() in jsoundfile_initformats(): the basic ones, then ours.
void registerBasicFormatsHook(void *manager)
{
    mx.registerBasic(manager);
    addFormats(manager);
}

// ---- ELF helpers ----------------------------------------------------------------------------
std::string buildId(const link_map *lm)
{
    std::string id;
    struct Find {
        const link_map *lm;
        std::string *id;
    } find{lm, &id};
    dl_iterate_phdr(
        [](dl_phdr_info *info, size_t, void *data) {
            auto *f = static_cast<Find *>(data);
            if (info->dlpi_addr != f->lm->l_addr)
                return 0;
            for (int i = 0; i < info->dlpi_phnum; ++i) {
                const ElfW(Phdr) &ph = info->dlpi_phdr[i];
                if (ph.p_type != PT_NOTE)
                    continue;
                const char *p = reinterpret_cast<const char *>(info->dlpi_addr + ph.p_vaddr), *end = p + ph.p_memsz;
                while (p + sizeof(ElfW(Nhdr)) <= end) {
                    const auto *n = reinterpret_cast<const ElfW(Nhdr) *>(p);
                    const char *name = p + sizeof *n, *desc = name + ((n->n_namesz + 3) & ~3u);
                    if (n->n_type == NT_GNU_BUILD_ID && n->n_namesz == 4 && !memcmp(name, "GNU", 4)) {
                        static const char hex[] = "0123456789abcdef";
                        for (unsigned k = 0; k < n->n_descsz; ++k)
                            *f->id += hex[uint8_t(desc[k]) >> 4], *f->id += hex[uint8_t(desc[k]) & 15];
                        return 1;
                    }
                    p = desc + ((n->n_descsz + 3) & ~3u);
                }
            }
            return 1;
        },
        &find);
    return id;
}

// ---- installing -----------------------------------------------------------------------------
// The Max runtimes this knows. jsoundfile_initformats() keeps the manager and the two tables in
// globals; three of its instructions (7 bytes, rip-relative, the displacement at +3) are read to
// check that they are where this expects them.
struct MaxBuild {
    const char *name;
    const char *buildId; // "": the file has none
    uintptr_t initFormats;
    uintptr_t manager, byName, byType;
    bool managerIsPointer;
    uintptr_t uses[3]; // instructions that address manager, byName, byType
    const char *readSamples; // C74RawAudioFormatReader::readSamples (JUCE 7 made the pointer const)
    const char *juceMp3;     // vtable of JUCE's MP3 format, if in the basic formats
};
const MaxBuild kMaxBuilds[] = {
    // Live 12.4.7, 12.4.16 and 12.4.17 (one file in all three)
    {"Max 9.1.5", "6144abdf509784a533b5c6eb7f678108a605f648", 0x90be10, 0x37838f0, 0x3783900, 0x3783908, true,
     {0x90be64, 0x90beb7, 0x90bec8}, "_ZN23C74RawAudioFormatReader11readSamplesEPKPiiixi", nullptr},
    // Live 11.3.43 (JUCE 5.4.3: its MP3 reader skips no encoder delay and reads MPEG-2 and 2.5 files
    // at twice their length)
    {"Max 8.5.8", "", 0x523550, 0x182e218, 0x182e240, 0x182e248, false, {0x52356c, 0x5235bf, 0x5235d0},
     "_ZN23C74RawAudioFormatReader11readSamplesEPPiiixi", "_ZTVN4juce14MP3AudioFormatE"},
};

// True when the instruction at `insn` addresses `target` (both offsets in the file).
bool addresses(uintptr_t base, uintptr_t insn, uintptr_t target)
{
    int32_t disp;
    memcpy(&disp, reinterpret_cast<const void *>(base + insn + 3), 4);
    return insn + 7 + uintptr_t(intptr_t(disp)) == target;
}

const MaxBuild *findBuild(void *handle, const link_map *lm)
{
    void *init = dlsym(handle, "_Z22jsoundfile_initformatsv");
    const std::string id = buildId(lm);
    for (const MaxBuild &b : kMaxBuilds) {
        if (id != b.buildId || !init || uintptr_t(init) - lm->l_addr != b.initFormats)
            continue;
        if (addresses(lm->l_addr, b.uses[0], b.manager) && addresses(lm->l_addr, b.uses[1], b.byName)
            && addresses(lm->l_addr, b.uses[2], b.byType))
            return &b;
    }
    trace("libMaxPlugLib.so is not a Max this knows (build ID \"%s\"), off\n", id.c_str());
    return nullptr;
}

std::mutex installLock;
bool maxDone = false;
bool on = false;

template <typename F> bool maxSym(F &f, const char *name)
{
    f = reinterpret_cast<F>(dlsym(mx.handle, name));
    return f != nullptr;
}

// The vtable `symbol` with `count` entries (and the 2 words before them), from libMaxPlugLib.so.
bool copyVtable(void **to, const char *symbol, int count)
{
    void **from = static_cast<void **>(dlsym(mx.handle, symbol));
    if (!from)
        return false;
    memcpy(to, from, sizeof(void *) * size_t(2 + count));
    return true;
}

// Called with the runtime just loaded (dlopen wrapper) or found (timer); once.
void installInMax(void *handle)
{
    std::lock_guard<std::mutex> guard(installLock);
    if (maxDone)
        return;
    maxDone = true;
    auto *lm = static_cast<link_map *>(handle);
    const MaxBuild *build = findBuild(handle, lm);
    if (!build)
        return;
    mx.handle = handle;
    mx.base = lm->l_addr;
    void **c74Format = static_cast<void **>(dlsym(handle, "_ZTV17C74RawAudioFormat"));
    void *c74Create = dlsym(handle, "_ZN17C74RawAudioFormat15createReaderForEPN4juce11InputStreamEb");
    void *getExtensions = dlsym(handle, "_ZNK4juce11AudioFormat17getFileExtensionsEv");
    void **c74Reader = static_cast<void **>(dlsym(handle, "_ZTV23C74RawAudioFormatReader"));
    void *c74Read = dlsym(handle, build->readSamples);
    const bool found =
        maxSym(mx.registerBasic, "_ZN4juce18AudioFormatManager20registerBasicFormatsEv")
        && maxSym(mx.registerFormat, "_ZN4juce18AudioFormatManager14registerFormatEPNS_11AudioFormatEb")
        && maxSym(mx.formatCtor, "_ZN4juce11AudioFormatC2ENS_9StringRefES1_")
        && maxSym(mx.readerCtor, "_ZN4juce17AudioFormatReaderC2EPNS_11InputStreamERKNS_6StringE")
        && maxSym(mx.readerDtor, "_ZN4juce17AudioFormatReaderD2Ev") && maxSym(mx.gensym, "gensym")
        && maxSym(mx.suffixToType, "fileformat_suffixtotype") && maxSym(mx.hashtabStoreFlags, "hashtab_storeflags")
        && c74Format && c74Create && getExtensions && c74Reader && c74Read
        && copyVtable(mx.formatVtable, "_ZTVN4juce11AudioFormatE", kFormatSlots)
        && copyVtable(mx.readerVtable, "_ZTVN4juce17AudioFormatReaderE", kReaderSlots);
    // The layout this relies on: Cycling's format has createReaderFor in slot 12, readSamples in 6.
    if (!found || c74Format[2 + 12] != c74Create || c74Format[2 + 2] != getExtensions || c74Reader[2 + 6] != c74Read) {
        trace("Max's JUCE parts are not as expected, off\n");
        return;
    }
    // Pure slots of juce::AudioFormat from Cycling's format (sample rates, bit depths, stereo, mono).
    for (int s : {4, 5, 6, 7})
        mx.formatVtable[2 + s] = c74Format[2 + s];
    mx.formatVtable[2 + 8] = reinterpret_cast<void *>(formatIsCompressed);
    mx.formatVtable[2 + 12] = reinterpret_cast<void *>(formatCreateReader);
    mx.formatVtable[2 + 15] = reinterpret_cast<void *>(formatCreateWriter);
    mx.readerVtable[2 + 0] = reinterpret_cast<void *>(readerDestroy);
    mx.readerVtable[2 + 1] = reinterpret_cast<void *>(readerDelete);
    mx.readerVtable[2 + 6] = reinterpret_cast<void *>(readerReadSamples);
    if (build->juceMp3) {
        void **v = static_cast<void **>(dlsym(handle, build->juceMp3));
        if (!v) {
            trace("JUCE's MP3 format not found, off\n");
            return;
        }
        mx.juceMp3Vtable = v + 2;
    }
    mx.managerAt = reinterpret_cast<void *>(mx.base + build->manager);
    mx.managerIsPointer = build->managerIsPointer;
    mx.byName = reinterpret_cast<void **>(mx.base + build->byName);
    mx.byType = reinterpret_cast<void **>(mx.base + build->byType);

    uintptr_t *slot = maxPltSlot(lm, "_ZN4juce18AudioFormatManager20registerBasicFormatsEv");
    if (!slot || !maxWriteSlot(slot, reinterpret_cast<uintptr_t>(registerBasicFormatsHook))) {
        trace("registerBasicFormats slot not found, off\n");
        return;
    }
    if (listMade()) // Max made its list already
        addFormats(manager());
    else
        trace("installed before Max's format list (%s)\n", build->name);
}

// Any Live build the shim knows (11.3.43 and 12; livebuild.h differs between the shims).
bool knownLive()
{
    return liveBuild() != LiveBuild::Unknown;
}

} // namespace

// From maxloads.cpp: libMaxPlugLib.so just loaded (before anything in it ran), or found later.
void maxRuntimeLoaded(void *handle)
{
    if (on)
        installInMax(handle);
}

// From the shim's start-up (menufix.cpp).
void installMaxAudioFormats()
{
    const char *off = getenv("LIVE_MAX_MP3");
    if ((off && !strcmp(off, "0")) || !knownLive() || !loadFfmpeg())
        return;
    on = true;
    startMaxLoads();
}
