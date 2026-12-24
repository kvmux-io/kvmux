// SPDX-License-Identifier: Apache-2.0
#include "core/spice/spiceimage.h"

#include <cstring>

namespace kvmux {

namespace {

// SPICE_BITMAP_FMT_*
enum { Bitmap1Le = 1, Bitmap1Be, Bitmap4Le, Bitmap4Be, Bitmap8, Bitmap16, Bitmap24, Bitmap32, BitmapRgba, BitmapA8 };
constexpr int kBitmapTopDown = 4; // SPICE_BITMAP_FLAGS_TOP_DOWN

// LZ_IMAGE_TYPE_*
enum { LzPlt1Le = 1, LzPlt1Be, LzPlt4Le, LzPlt4Be, LzPlt8, LzRgb16, LzRgb24, LzRgb32, LzRgba, LzXxxa, LzA8 };
constexpr qsizetype kLzHeader = 28;
constexpr quint32 kLzMagic = 0x20205a4c; // "LZ  ", read from the end
constexpr qsizetype kLzMaxDistance = 8191;
constexpr int kMaxSide = 16384;

quint32 colour(const QList<quint32> &palette, uint index)
{
	return palette.isEmpty() ? 0xff000000 : 0xff000000 | palette.at(index % uint(palette.size()));
}

struct Input {
	const uchar *at;
	const uchar *end;
	bool ok = true;
	uint byte()
	{
		if (at < end)
			return *at++;
		ok = false;
		return 0;
	}
	quint32 word() // 32 bits, highest byte first
	{
		const quint32 a = byte(), b = byte(), c = byte(), d = byte();
		return a << 24 | b << 16 | c << 8 | d;
	}
};

// One run through LZ data, which fills total pixels of out. The data is a row of two things:
// pixels written out, and "the same as so many pixels, so far back". What a written pixel is
// depends on kind: three bytes of colour, two bytes of 15-bit colour, one byte of transparency,
// or a byte of palette indexes that stands for one, two or eight pixels.
enum class Pass { Colour, Colour16, Alpha, Palette8, Palette4Be, Palette4Le, Palette1Be, Palette1Le, AlphaOnly };

bool lzPass(Input &in, quint32 *out, qsizetype total, Pass pass, const QList<quint32> &palette)
{
	const int perByte = pass == Pass::Palette4Be || pass == Pass::Palette4Le ? 2 : pass == Pass::Palette1Be || pass == Pass::Palette1Le ? 8 : 1;
	const int bias = pass == Pass::Colour ? 1 : pass == Pass::Colour16 ? 2 : 3;
	const bool alpha = pass == Pass::Alpha;
	qsizetype at = 0;
	while (at < total) {
		const uint control = in.byte();
		if (!in.ok)
			return false;
		if (control >= 32) {
			qsizetype length = qsizetype(control >> 5) - 1;
			qsizetype back = qsizetype(control & 31) << 8;
			if (length == 6) {
				uint more;
				do {
					more = in.byte();
					length += more;
				} while (more == 255 && in.ok);
			}
			const uint low = in.byte();
			back += low;
			if (low == 255 && back - low == (31 << 8)) {
				back = qsizetype(in.byte()) << 8;
				back += in.byte();
				back += kLzMaxDistance;
			}
			length = (length + bias) * perByte;
			back = (back + 1) * perByte;
			if (!in.ok || length > total - at || back > at)
				return false;
			const quint32 *from = out + at - back;
			quint32 *to = out + at;
			if (alpha) {
				for (qsizetype i = 0; i < length; ++i)
					to[i] = (to[i] & 0x00ffffff) | (from[i] & 0xff000000);
			} else {
				for (qsizetype i = 0; i < length; ++i) // they may overlap: one after the other
					to[i] = from[i];
			}
			at += length;
			continue;
		}
		qsizetype count = qsizetype(control) + 1;
		if (count * perByte > total - at)
			return false;
		for (; count > 0; --count) {
			switch (pass) {
			case Pass::Colour: {
				const quint32 b = in.byte(), g = in.byte(), r = in.byte();
				out[at++] = 0xff000000 | r << 16 | g << 8 | b;
				break;
			}
			case Pass::Colour16: {
				const quint32 pixel = in.byte() << 8 | in.byte();
				const quint32 r = (pixel >> 10) & 31, g = (pixel >> 5) & 31, b = pixel & 31;
				out[at++] = 0xff000000 | (r << 3 | r >> 2) << 16 | (g << 3 | g >> 2) << 8 | (b << 3 | b >> 2);
				break;
			}
			case Pass::Alpha:
				out[at] = (out[at] & 0x00ffffff) | in.byte() << 24;
				++at;
				break;
			case Pass::AlphaOnly:
				out[at++] = in.byte() << 24;
				break;
			case Pass::Palette8:
				out[at++] = colour(palette, in.byte());
				break;
			case Pass::Palette4Be:
			case Pass::Palette4Le: {
				const uint byte = in.byte();
				const uint first = pass == Pass::Palette4Be ? byte >> 4 : byte & 15, second = pass == Pass::Palette4Be ? byte & 15 : byte >> 4;
				out[at++] = colour(palette, first);
				out[at++] = colour(palette, second);
				break;
			}
			case Pass::Palette1Be:
			case Pass::Palette1Le: {
				const uint byte = in.byte();
				for (int i = 0; i < 8; ++i)
					out[at++] = colour(palette, (byte >> (pass == Pass::Palette1Be ? 7 - i : i)) & 1);
				break;
			}
			}
		}
		if (!in.ok)
			return false;
	}
	return true;
}

void flip(QImage *image)
{
	*image = std::move(*image).flipped(Qt::Vertical);
}

} // namespace

QImage spiceLzImage(const uchar *data, qsizetype size, const QList<quint32> &palette)
{
	Input in{data, data + size};
	if (size < kLzHeader || in.word() != kLzMagic)
		return {};
	in.word(); // the version
	const int type = int(in.word());
	const int width = int(in.word()), height = int(in.word()), stride = int(in.word());
	const bool topDown = in.word() != 0;
	if (width <= 0 || height <= 0 || width > kMaxSide || height > kMaxSide || stride <= 0 || stride > kMaxSide * 4)
		return {};

	QImage image;
	bool ok = false;
	switch (type) {
	case LzRgb16:
	case LzRgb24:
	case LzRgb32:
	case LzRgba: {
		image = QImage(width, height, type == LzRgba ? QImage::Format_ARGB32_Premultiplied : QImage::Format_RGB32);
		if (image.isNull() || image.bytesPerLine() != qsizetype(width) * 4)
			return {};
		auto *pixels = reinterpret_cast<quint32 *>(image.bits());
		const qsizetype total = qsizetype(width) * height;
		ok = lzPass(in, pixels, total, type == LzRgb16 ? Pass::Colour16 : Pass::Colour, palette);
		if (ok && type == LzRgba)
			ok = lzPass(in, pixels, total, Pass::Alpha, palette);
		break;
	}
	case LzXxxa:
	case LzA8: {
		image = QImage(width, height, QImage::Format_ARGB32_Premultiplied);
		if (image.isNull())
			return {};
		ok = lzPass(in, reinterpret_cast<quint32 *>(image.bits()), qsizetype(width) * height, Pass::AlphaOnly, palette);
		break;
	}
	case LzPlt1Le:
	case LzPlt1Be:
	case LzPlt4Le:
	case LzPlt4Be:
	case LzPlt8: {
		// Rows of whole bytes: a row may hold more pixels than the picture is wide.
		const int perByte = type == LzPlt8 ? 1 : type == LzPlt4Le || type == LzPlt4Be ? 2 : 8;
		const int rowPixels = stride * perByte;
		if (rowPixels < width)
			return {};
		QImage rows(rowPixels, height, QImage::Format_RGB32);
		if (rows.isNull())
			return {};
		const Pass pass = type == LzPlt8 ? Pass::Palette8 : type == LzPlt4Be ? Pass::Palette4Be : type == LzPlt4Le ? Pass::Palette4Le
			: type == LzPlt1Be ? Pass::Palette1Be : Pass::Palette1Le;
		ok = lzPass(in, reinterpret_cast<quint32 *>(rows.bits()), qsizetype(rowPixels) * height, pass, palette);
		image = rowPixels == width ? rows : rows.copy(0, 0, width, height);
		break;
	}
	default:
		return {};
	}
	if (!ok)
		return {};
	if (!topDown)
		flip(&image);
	return image;
}

bool spiceLzAlpha(const uchar *data, qsizetype size, QImage *image)
{
	Input in{data, data + size};
	if (size < kLzHeader || in.word() != kLzMagic)
		return false;
	in.word();
	const int type = int(in.word());
	const int width = int(in.word()), height = int(in.word());
	in.word(); // the stride
	const bool topDown = in.word() != 0;
	if (type != LzXxxa || width != image->width() || height != image->height())
		return false;
	QImage result = image->convertToFormat(QImage::Format_ARGB32);
	if (!topDown)
		flip(&result);
	if (!lzPass(in, reinterpret_cast<quint32 *>(result.bits()), qsizetype(width) * height, Pass::Alpha, {}))
		return false;
	if (!topDown)
		flip(&result);
	// The colours came without their transparency worked in; the format's rule is that it is.
	*image = result.convertToFormat(QImage::Format_ARGB32_Premultiplied);
	return true;
}

QImage spiceBitmap(int format, int flags, int width, int height, int stride, const uchar *data, qsizetype size,
	const QList<quint32> &palette)
{
	if (width <= 0 || height <= 0 || width > kMaxSide || height > kMaxSide || stride <= 0 || qsizetype(stride) * height > size)
		return {};
	QImage image;
	const auto rowsOf = [&](QImage::Format wire, int bytesPerPixel, QImage::Format wanted) {
		if (qsizetype(width) * bytesPerPixel > stride)
			return QImage();
		// A copy: the data belongs to a message that goes away.
		return QImage(data, width, height, stride, wire).convertToFormat(wanted);
	};
	switch (format) {
	case Bitmap32:
		image = rowsOf(QImage::Format_RGB32, 4, QImage::Format_RGB32);
		break;
	case BitmapRgba:
		image = rowsOf(QImage::Format_ARGB32_Premultiplied, 4, QImage::Format_ARGB32_Premultiplied);
		break;
	case Bitmap24:
		image = rowsOf(QImage::Format_BGR888, 3, QImage::Format_RGB32);
		break;
	case Bitmap16:
		image = rowsOf(QImage::Format_RGB555, 2, QImage::Format_RGB32);
		break;
	case BitmapA8:
		image = rowsOf(QImage::Format_Alpha8, 1, QImage::Format_ARGB32_Premultiplied);
		break;
	case Bitmap8:
	case Bitmap4Le:
	case Bitmap4Be:
	case Bitmap1Le:
	case Bitmap1Be: {
		const int bits = format == Bitmap8 ? 8 : format == Bitmap4Le || format == Bitmap4Be ? 4 : 1;
		if ((qsizetype(width) * bits + 7) / 8 > stride)
			return {};
		const bool lowFirst = format == Bitmap4Le || format == Bitmap1Le;
		image = QImage(width, height, QImage::Format_RGB32);
		if (image.isNull())
			return {};
		for (int y = 0; y < height; ++y) {
			const uchar *row = data + qsizetype(y) * stride;
			auto *out = reinterpret_cast<quint32 *>(image.scanLine(y));
			for (int x = 0; x < width; ++x) {
				uint index;
				if (bits == 8)
					index = row[x];
				else if (bits == 4)
					index = (row[x / 2] >> ((x % 2 == 0) != lowFirst ? 4 : 0)) & 15;
				else
					index = (row[x / 8] >> (lowFirst ? x % 8 : 7 - x % 8)) & 1;
				out[x] = colour(palette, index);
			}
		}
		break;
	}
	default:
		return {};
	}
	if (image.isNull())
		return {};
	image.detach();
	if (!(flags & kBitmapTopDown))
		flip(&image);
	return image;
}

} // namespace kvmux
