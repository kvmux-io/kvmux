// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <QImage>
#include <QList>

namespace kvmux {

// The picture formats of the SPICE protocol that are its own: plain bitmaps, and its "LZ"
// compression. Both give a QImage of Format_RGB32, or Format_ARGB32_Premultiplied for a
// picture with transparency. A null image: the data is not what it should be.

// A plain bitmap. format and flags are the protocol's (SPICE_BITMAP_FMT_*, SPICE_BITMAP_FLAGS_*);
// palette is for the formats that have one, as 0x00RRGGBB.
QImage spiceBitmap(int format, int flags, int width, int height, int stride, const uchar *data, qsizetype size,
	const QList<quint32> &palette);

// An LZ picture: a header that says what it is, then the compressed pixels.
QImage spiceLzImage(const uchar *data, qsizetype size, const QList<quint32> &palette);

// LZ data that holds only the transparency of a picture that came another way (a JPEG): it is
// put into image, which becomes Format_ARGB32_Premultiplied. False: the data does not fit.
bool spiceLzAlpha(const uchar *data, qsizetype size, QImage *image);

} // namespace kvmux
