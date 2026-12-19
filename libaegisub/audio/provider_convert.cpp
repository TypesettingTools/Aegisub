// Copyright (c) 2014, Thomas Goyne <plorkyeran@aegisub.org>
//
// Permission to use, copy, modify, and distribute this software for any
// purpose with or without fee is hereby granted, provided that the above
// copyright notice and this permission notice appear in all copies.
//
// THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
// WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
// MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
// ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
// WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
// ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
// OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
//
// Aegisub Project http://www.aegisub.org/

#include "libaegisub/audio/provider.h"

#include <libaegisub/endian.h>
#include <libaegisub/log.h>

#include <algorithm>
#include <array>
#include <limits>
#include <numbers>
#include <numeric>
#include <ranges>
#include <span>
#include <string_view>

using namespace agi;

/// Anything integral -> 16 bit signed machine-endian audio converter
namespace {
int64_t AssembleSample(std::span<uint8_t> data) {
	const auto accumulate_bytes = [](auto view) {
		return std::accumulate(view.begin(), view.end(), int64_t{0},
			[](int64_t acc, uint8_t value) {
				return (acc << 8) + value;
			});
	};

	if (endian::IsBigEndian)
		return accumulate_bytes(data);

	return accumulate_bytes(data | std::views::reverse);
}

template<class Target>
class BitdepthConvertAudioProvider final : public AudioProviderWrapper<> {
	int src_bytes_per_sample;
	mutable std::vector<uint8_t> src_buf;

public:
	BitdepthConvertAudioProvider(std::unique_ptr<AudioProvider> src) : AudioProviderWrapper(std::move(src)) {
		if (bytes_per_sample > 8)
			throw AudioProviderError("Audio format converter: audio with bitdepths greater than 64 bits/sample is currently unsupported");

		src_bytes_per_sample = bytes_per_sample;
		bytes_per_sample = sizeof(Target);
	}

	void FillBuffer(void *buf, int64_t start, int64_t count) const override {
		src_buf.resize(count * src_bytes_per_sample * channels);
		source->GetAudio(src_buf.data(), start, count);

		auto dest = static_cast<int16_t*>(buf);

		for (int64_t i = 0; i < count * channels; ++i) {
			int64_t sample = 0;

			// 8 bits per sample is assumed to be unsigned with a bias of 127,
			// while everything else is assumed to be signed with zero bias
			if (src_bytes_per_sample == 1)
				sample = src_buf[i] - 128;
			else {
				sample = AssembleSample(std::span(src_buf.data() + i * src_bytes_per_sample, src_bytes_per_sample));
			}

			if (src_bytes_per_sample > static_cast<int>(sizeof(Target)))
				sample /= 1LL << (src_bytes_per_sample - sizeof(Target)) * 8;
			else if (src_bytes_per_sample < static_cast<int>(sizeof(Target)))
				sample *=  1LL << (sizeof(Target) - src_bytes_per_sample ) * 8;

			dest[i] = static_cast<Target>(sample);
		}
	}
};

/// Floating point -> 16 bit signed machine-endian audio converter
template<class Source, class Target>
class FloatConvertAudioProvider final : public AudioProviderWrapper<> {
	mutable std::vector<Source> src_buf;

public:
	FloatConvertAudioProvider(std::unique_ptr<AudioProvider> src) : AudioProviderWrapper(std::move(src)) {
		bytes_per_sample = sizeof(Target);
		float_samples = false;
	}

	void FillBuffer(void *buf, int64_t start, int64_t count) const override {
		src_buf.resize(count * channels);
		source->GetAudio(&src_buf[0], start, count);

		auto dest = static_cast<Target*>(buf);

		for (int i = 0; i < count * channels; ++i) {
			Source expanded;
			if (src_buf[i] < 0)
				expanded = static_cast<Target>(-src_buf[i] * std::numeric_limits<Target>::min() - 0.5);
			else
				expanded = static_cast<Target>(src_buf[i] * std::numeric_limits<Target>::max() + 0.5);

			dest[i] = expanded < std::numeric_limits<Target>::min() ? std::numeric_limits<Target>::min() :
			          expanded > std::numeric_limits<Target>::max() ? std::numeric_limits<Target>::max() :
			                                                          static_cast<Target>(expanded);
		}
	}
};

/// Downmix interleaved 16-bit signed machine-endian audio to mono or stereo.
///
/// Unlike the other provider wrappers this wrapper does not take ownership of the inner provider:
/// The downmix provider is instantiated by consumers (which only get a view of the active provider),
/// while the other conversion providers are instantiated by the audio provider factory and stored in the Project.
///
/// For now we can still keep track of all the ownerships like this; if it gets even more complicated,
/// we can give up and switch to just using shared_ptrs everywhere.
class DownmixAudioProvider final : public AudioProviderWrapper<AudioProvider *> {
	const int src_channels;
	std::vector<std::array<double, 2>> gains;
	mutable std::vector<int16_t> src_buf;

public:
	DownmixAudioProvider(AudioProvider *src, int output_channels)
	: AudioProviderWrapper(src)
	, src_channels(channels)
	{
		if ((output_channels != 1 && output_channels != 2) || output_channels > src_channels)
			throw AudioProviderError("Invalid channel count for audio downmix");
		if (src_channels == output_channels) return;

		gains.resize(src_channels);

		// The generic provider has no speaker metadata. Assume front L/R and
		// common surround orders, and center extra channels for unknown counts.
		// The defaults below are 3.0, quad, 5.0, 5.1, 6.1, and 7.1.
		static constexpr std::string_view extra_channels[] = {
			"C", "LR", "CLR", "C-LR", "C-CLR", "C-LRLR"
		};
		auto layout = src_channels >= 3 && src_channels <= 8 ? extra_channels[src_channels - 3] : std::string_view{};
		constexpr double surround_gain = std::numbers::sqrt2 / 2;
		gains[0] = {1, 0};
		gains[1] = {0, 1};

		std::array<double, 2> totals{1, 1};
		for (size_t i = 0; i < gains.size() - 2; ++i) {
			char speaker = i < layout.size() ? layout[i] : 'C';
			auto &gain = gains[i + 2];
			// A dash marks LFE, which is omitted from both mixes.
			gain = {speaker == 'R' || speaker == '-' ? 0. : surround_gain,
			        speaker == 'L' || speaker == '-' ? 0. : surround_gain};
			totals[0] += gain[0];
			totals[1] += gain[1];
		}

		// Leave enough headroom for all speakers to peak at the same time.
		double max_gain = std::max(totals[0], totals[1]);
		for (auto &gain : gains) {
			// Mono folds the stereo matrix together before quantizing samples.
			if (output_channels == 1)
				gain[0] = (gain[0] + gain[1]) / 2;

			gain[0] /= max_gain;
			gain[1] /= max_gain;
		}

		channels = output_channels;
	}

	void FillBuffer(void *buf, int64_t start, int64_t count) const override {
		if (channels == src_channels)
			return source->GetAudio(buf, start, count);

		src_buf.resize(count * src_channels);
		source->GetAudio(&src_buf[0], start, count);

		auto dst = static_cast<int16_t*>(buf);
		auto src = src_buf.data();
		for (int64_t frame = 0; frame < count; ++frame, src += src_channels) {
			for (int output = 0; output < channels; ++output) {
				double sample = 0;
				for (int channel = 0; channel < src_channels; ++channel)
					sample += src[channel] * gains[channel][output];

				*dst++ = static_cast<int16_t>(sample);
			}
		}
	}
};

/// Sample doubler with linear interpolation for the samples provider
/// Requires 16-bit input
class SampleDoublingAudioProvider final : public AudioProviderWrapper<> {
public:
	SampleDoublingAudioProvider(std::unique_ptr<AudioProvider> src) : AudioProviderWrapper(std::move(src)) {
		sample_rate *= 2;
		num_sample_frames *= 2;
		decoded_sample_frames = decoded_sample_frames * 2;
	}

	void FillBuffer(void *buf, int64_t start, int64_t count) const override {
		int16_t *src, *dst = static_cast<int16_t *>(buf);

		// We need to always get at least two samples to be able to interpolate
		std::vector<int16_t> srcbuf;
		if (count == 1) {
			srcbuf.resize(2 * channels);

			source->GetAudio(srcbuf.data(), start / 2, 2);
			src = srcbuf.data();
		}
		else {
			source->GetAudio(buf, start / 2, (start + count) / 2 - start / 2 + 1);
			src = dst;
		}

		// walking backwards so that the conversion can be done in place
		for (; count > 0; --count) {
			auto src_index = (start + count - 1) / 2 - start / 2;
			auto i = count - 1;

			for (int channel = 0; channel < channels; channel++) {
				if ((start + i) & 1)
					dst[i * channels + channel] = (int16_t)(((int32_t)src[src_index * channels + channel] + src[(src_index + 1) * channels + channel]) / 2);
				else
					dst[i * channels + channel] = src[src_index * channels + channel];
			}
		}
	}
};
}

namespace agi {
std::unique_ptr<AudioProvider> CreateConvertAudioProvider(std::unique_ptr<AudioProvider> provider) {
	// Ensure 16-bit audio with proper endianness
	if (provider->AreSamplesFloat()) {
		LOG_D("audio_provider") << "Converting float to S16";
		if (provider->GetBytesPerSample() == sizeof(float))
			provider = std::make_unique<FloatConvertAudioProvider<float, int16_t>>(std::move(provider));
		else
			provider = std::make_unique<FloatConvertAudioProvider<double, int16_t>>(std::move(provider));
	}
	if (provider->GetBytesPerSample() != 2) {
		LOG_D("audio_provider") << "Converting " << provider->GetBytesPerSample() << " bytes per sample or wrong endian to S16";
		provider = std::make_unique<BitdepthConvertAudioProvider<int16_t>>(std::move(provider));
	}

	// Some players don't like low sample rate audio
	while (provider->GetSampleRate() < 32000) {
		LOG_D("audio_provider") << "Doubling sample rate";
		provider = std::make_unique<SampleDoublingAudioProvider>(std::move(provider));
	}

	return provider;
}

std::unique_ptr<AudioProvider> CreateDownmixAudioProvider(AudioProvider *provider, int output_channels) {
	return std::make_unique<DownmixAudioProvider>(provider, output_channels);
}

}
