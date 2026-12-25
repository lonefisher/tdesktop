#pragma once

namespace Media::Streaming {

enum class VideoMatrix {
	Unspecified,
	Bt601,
	Bt709,
	Bt2020,
};

struct VideoColor {
	VideoMatrix matrix = VideoMatrix::Unspecified;
	bool fullRange = false;
};

[[nodiscard]] inline VideoColor ResolveVideoColor(
		VideoMatrix matrix,
		bool fullRange,
		int height) {
	if (matrix == VideoMatrix::Unspecified) {
		matrix = (height >= 720) ? VideoMatrix::Bt709 : VideoMatrix::Bt601;
	}
	return { matrix, fullRange };
}

}
