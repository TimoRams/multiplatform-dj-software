#include "audio/formats/AudioFormats.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/common.h>
#include <libavutil/mem.h>
#include <libavutil/samplefmt.h>
}

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdint>
#include <limits>
#include <memory>
#include <type_traits>

namespace brockdj::audio {
namespace {

int readStream(void* stream, std::uint8_t* buffer, int bytes)
{
    const int read = static_cast<juce::InputStream*>(stream)->read(buffer, bytes);
    return read > 0 ? read : AVERROR_EOF;
}

std::int64_t seekStream(void* stream, std::int64_t offset, int mode)
{
    auto& input = *static_cast<juce::InputStream*>(stream);
    mode &= ~AVSEEK_FORCE;
    const auto length = input.getTotalLength();
    if (mode == AVSEEK_SIZE) return length >= 0 ? length : AVERROR(ENOSYS);
    const auto base = mode == SEEK_SET ? 0
        : mode == SEEK_CUR ? input.getPosition()
        : mode == SEEK_END ? length : -1;
    if (base < 0 || offset < -base || offset > std::numeric_limits<std::int64_t>::max() - base)
        return AVERROR(EINVAL);
    const auto position = base + offset;
    return input.setPosition(position) && input.getPosition() == position ? position : AVERROR(EIO);
}

class M4aReader final : public juce::AudioFormatReader {
public:
    explicit M4aReader(juce::InputStream* stream)
        : AudioFormatReader(stream, "M4A")
    {}

    ~M4aReader() override
    {
        av_frame_free(&m_frame);
        av_packet_free(&m_packet);
        avcodec_free_context(&m_codec);
        avformat_close_input(&m_container);
        if (m_io) {
            av_freep(&m_io->buffer);
            avio_context_free(&m_io);
        }
    }

    bool open()
    {
        if (!input || input->getTotalLength() <= 0) return false;
        constexpr int ioBufferSize = 32 * 1024;
        auto* buffer = static_cast<std::uint8_t*>(av_malloc(ioBufferSize));
        if (!buffer) return false;
        m_io = avio_alloc_context(buffer, ioBufferSize, 0, input, readStream, nullptr, seekStream);
        if (!m_io) {
            av_free(buffer);
            return false;
        }
        m_container = avformat_alloc_context();
        const auto* mov = av_find_input_format("mov");
        if (!m_container || !mov) return false;
        m_container->pb = m_io;
        m_container->flags |= AVFMT_FLAG_CUSTOM_IO;
        // An M4A reader consumes only the seekable stream supplied by JUCE.
        m_container->io_open = [](AVFormatContext*, AVIOContext**, const char*, int, AVDictionary**) {
            return AVERROR(ENOSYS);
        };
        if (avformat_open_input(&m_container, nullptr, mov, nullptr) < 0
            || avformat_find_stream_info(m_container, nullptr) < 0) return false;

        m_streamIndex = av_find_best_stream(m_container, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);
        if (m_streamIndex < 0) return false;
        m_stream = m_container->streams[m_streamIndex];
        const auto* params = m_stream->codecpar;
        if (params->codec_id != AV_CODEC_ID_AAC && params->codec_id != AV_CODEC_ID_ALAC) return false;
        const auto* decoder = avcodec_find_decoder(params->codec_id);
        if (!decoder) return false;
        m_codec = avcodec_alloc_context3(decoder);
        m_packet = av_packet_alloc();
        m_frame = av_frame_alloc();
        if (!m_codec || !m_packet || !m_frame || avcodec_parameters_to_context(m_codec, params) < 0)
            return false;
        m_codec->pkt_timebase = m_stream->time_base;
        m_codec->thread_count = 1;
        if (avcodec_open2(m_codec, decoder, nullptr) < 0) return false;
        const int rate = m_codec->sample_rate;
        if (rate <= 0 || m_codec->ch_layout.nb_channels <= 0 || m_codec->ch_layout.nb_channels > 32
            || m_stream->time_base.num <= 0 || m_stream->time_base.den <= 0)
            return false;

        sampleRate = rate;
        numChannels = static_cast<unsigned>(m_codec->ch_layout.nb_channels);
        usesFloatingPointData = true;
        bitsPerSample = 32;
        m_sampleTimeBase = AVRational{1, rate};
        m_timestampOrigin = m_stream->start_time == AV_NOPTS_VALUE ? 0 : m_stream->start_time;
        if (m_stream->duration > 0) {
            lengthInSamples = av_rescale_q(m_stream->duration, m_stream->time_base, m_sampleTimeBase);
        } else if (m_container->duration > 0) {
            lengthInSamples = av_rescale_q(m_container->duration, AVRational{1, AV_TIME_BASE}, m_sampleTimeBase);
        }
        m_seekPreroll = params->codec_id == AV_CODEC_ID_AAC ? rate / 4 : 0;
        return lengthInSamples > 0;
    }

    bool readSamples(int* const* dest, int channels, int offset,
                     juce::int64 start, int count) override
    {
        if (count <= 0) return true;
        clearSamplesBeyondAvailableLength(dest, channels, offset, std::min(start, lengthInSamples),
                                          count, lengthInSamples);
        if (count <= 0) return true;

        // Keep the decoded frame and the decoder's sequential state across
        // small page reads. For a seek, decode AAC preroll before copying PCM.
        if (start != m_readPosition && (start < m_frameStart || start >= frameEnd())
            && !seek(start))
            return false;
        m_readPosition = -1;

        while (count > 0) {
            if (start >= frameEnd() && !decodeFrame()) return false;
            if (start < m_frameStart) {
                const int gap = static_cast<int>(std::min<juce::int64>(m_frameStart - start, count));
                for (int channel = 0; channel < channels; ++channel)
                    if (dest[channel]) std::fill_n(reinterpret_cast<float*>(dest[channel]) + offset, gap, 0.0f);
                start += gap;
                offset += gap;
                count -= gap;
                continue;
            }
            if (start >= frameEnd()) continue; // preroll belongs before this request
            const int copied = static_cast<int>(std::min<juce::int64>(frameEnd() - start, count));
            const int skip = static_cast<int>(start - m_frameStart);
            if (!copyFrame(dest, channels, offset, skip, copied)) return false;
            start += copied;
            offset += copied;
            count -= copied;
        }
        m_readPosition = start;
        return true;
    }

private:
    juce::int64 frameEnd() const { return av_sat_add64(m_frameStart, m_frame->nb_samples); }

    bool seek(juce::int64 sample)
    {
        const auto warmup = std::max<juce::int64>(0, sample - m_seekPreroll);
        // Request a timestamp before zero for AAC to keep its priming packet.
        const auto seekFrom = warmup == 0 ? -m_seekPreroll : warmup;
        const auto timestamp = av_rescale_q(seekFrom, m_sampleTimeBase, m_stream->time_base);
        if (av_seek_frame(m_container, m_streamIndex, av_sat_add64(m_timestampOrigin, timestamp), AVSEEK_FLAG_BACKWARD) < 0)
            return false;
        avcodec_flush_buffers(m_codec);
        av_packet_unref(m_packet);
        av_frame_unref(m_frame);
        m_frameStart = 0;
        m_nextFrameStart = warmup;
        m_draining = false;
        return true;
    }

    bool decodeFrame()
    {
        for (;;) {
            av_frame_unref(m_frame);
            const int received = avcodec_receive_frame(m_codec, m_frame);
            if (received == 0) {
                if (m_frame->sample_rate != int(sampleRate) || m_frame->ch_layout.nb_channels != int(numChannels)
                    || m_frame->nb_samples <= 0)
                    return false;
                const auto timestamp = m_frame->best_effort_timestamp;
                m_frameStart = timestamp == AV_NOPTS_VALUE ? m_nextFrameStart
                    : av_rescale_q(av_sat_sub64(timestamp, m_timestampOrigin), m_stream->time_base, m_sampleTimeBase);
                m_nextFrameStart = frameEnd();
                return true;
            }
            if (received != AVERROR(EAGAIN) || m_draining) return false;

            int read;
            do {
                av_packet_unref(m_packet);
                read = av_read_frame(m_container, m_packet);
            } while (read >= 0 && m_packet->stream_index != m_streamIndex);
            if (read < 0 && read != AVERROR_EOF) return false;
            m_draining = read == AVERROR_EOF;
            if (avcodec_send_packet(m_codec, m_draining ? nullptr : m_packet) < 0) return false;
        }
    }

    template<typename Sample>
    void convertFrame(int* const* dest, int channels, int offset, int skip, int count,
                      bool planar, float scale) const
    {
        for (int channel = 0; channel < channels; ++channel) {
            if (!dest[channel]) continue;
            const auto* src = reinterpret_cast<const Sample*>(m_frame->extended_data[planar ? channel : 0]);
            auto* target = reinterpret_cast<float*>(dest[channel]) + offset;
            const int stride = planar ? 1 : static_cast<int>(numChannels);
            src += skip * stride + (planar ? 0 : channel);
            if constexpr (std::is_same_v<Sample, float>) {
                if (planar) {
                    std::copy_n(src, count, target);
                    continue;
                }
            }
            for (int i = 0; i < count; ++i) target[i] = static_cast<float>(src[i * stride]) * scale;
        }
    }

    bool copyFrame(int* const* dest, int channels, int offset, int skip, int count) const
    {
        const auto format = static_cast<AVSampleFormat>(m_frame->format);
        const bool planar = av_sample_fmt_is_planar(format) != 0;
        switch (av_get_packed_sample_fmt(format)) {
        case AV_SAMPLE_FMT_FLT: convertFrame<float>(dest, channels, offset, skip, count, planar, 1.0f); return true;
        case AV_SAMPLE_FMT_S16: convertFrame<std::int16_t>(dest, channels, offset, skip, count, planar, 0x1p-15f); return true;
        case AV_SAMPLE_FMT_S32: convertFrame<std::int32_t>(dest, channels, offset, skip, count, planar, 0x1p-31f); return true;
        default: return false;
        }
    }

    AVFormatContext* m_container = nullptr;
    AVIOContext* m_io = nullptr;
    AVCodecContext* m_codec = nullptr;
    AVStream* m_stream = nullptr;
    AVPacket* m_packet = nullptr;
    AVFrame* m_frame = nullptr;
    AVRational m_sampleTimeBase{};
    int m_streamIndex = -1;
    int m_seekPreroll = 0;
    std::int64_t m_timestampOrigin = 0;
    juce::int64 m_frameStart = 0;
    juce::int64 m_nextFrameStart = 0;
    juce::int64 m_readPosition = 0;
    bool m_draining = false;
};

class M4aAudioFormat final : public juce::AudioFormat {
public:
    M4aAudioFormat() : AudioFormat("M4A", ".m4a") {}
    juce::Array<int> getPossibleSampleRates() override { return {}; }
    juce::Array<int> getPossibleBitDepths() override { return {}; }
    bool canDoStereo() override { return true; }
    bool canDoMono() override { return true; }
    bool isCompressed() override { return true; }

    juce::AudioFormatReader* createReaderFor(juce::InputStream* stream, bool deleteOnFailure) override
    {
        auto reader = std::make_unique<M4aReader>(stream);
        if (reader->open()) return reader.release();
        if (!deleteOnFailure) reader->input = nullptr;
        return nullptr;
    }

    std::unique_ptr<juce::AudioFormatWriter> createWriterFor(
        std::unique_ptr<juce::OutputStream>&, const juce::AudioFormatWriterOptions&) override
    {
        return nullptr;
    }
};

} // namespace

void registerM4aAudioFormat(juce::AudioFormatManager& manager)
{
    manager.registerFormat(new M4aAudioFormat(), false);
}

} // namespace brockdj::audio
