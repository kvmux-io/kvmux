// SPDX-License-Identifier: Apache-2.0
#include "core/spice/spiceticket.h"

#include <QCryptographicHash>
#include <QRandomGenerator>

#include <vector>

namespace kvmux {

namespace {

// Whole numbers of any size, as 32-bit pieces with the lowest first.
using Number = std::vector<quint32>;

Number numberFromBytes(const QByteArray &bigEndian, size_t pieces)
{
	Number number(pieces, 0);
	for (qsizetype i = 0; i < bigEndian.size(); ++i) {
		const size_t bit = size_t(bigEndian.size() - 1 - i) * 8;
		if (bit / 32 < pieces)
			number[bit / 32] |= quint32(quint8(bigEndian.at(i))) << (bit % 32);
	}
	return number;
}

QByteArray bytesFromNumber(const Number &number, qsizetype length)
{
	QByteArray bytes(length, '\0');
	for (qsizetype i = 0; i < length; ++i) {
		const size_t bit = size_t(length - 1 - i) * 8;
		if (bit / 32 < number.size())
			bytes[i] = char(number[bit / 32] >> (bit % 32));
	}
	return bytes;
}

bool atLeast(const Number &a, const Number &b)
{
	for (size_t i = a.size(); i-- > 0;) {
		if (a[i] != b[i])
			return a[i] > b[i];
	}
	return true;
}

void subtract(Number &a, const Number &b)
{
	quint64 borrow = 0;
	for (size_t i = 0; i < a.size(); ++i) {
		const quint64 difference = quint64(a[i]) - b[i] - borrow;
		a[i] = quint32(difference);
		borrow = (difference >> 32) & 1;
	}
}

// a * b mod modulus, one bit of a at a time. All three have one piece more than the modulus
// needs, so that a doubled or added value still fits.
Number multiply(const Number &a, const Number &b, const Number &modulus)
{
	Number result(modulus.size(), 0);
	for (size_t bit = a.size() * 32; bit-- > 0;) {
		quint32 carry = 0;
		for (quint32 &piece : result) {
			const quint32 next = piece >> 31;
			piece = (piece << 1) | carry;
			carry = next;
		}
		if (atLeast(result, modulus))
			subtract(result, modulus);
		if ((a[bit / 32] >> (bit % 32)) & 1) {
			quint64 sum = 0;
			for (size_t i = 0; i < result.size(); ++i) {
				sum += quint64(result[i]) + b[i];
				result[i] = quint32(sum);
				sum >>= 32;
			}
			if (atLeast(result, modulus))
				subtract(result, modulus);
		}
	}
	return result;
}

// One element of DER: its tag must be the wanted one. On return, *at is its content's start
// and the result its length, or -1.
qsizetype derElement(const QByteArray &der, qsizetype *at, quint8 tag)
{
	if (*at + 2 > der.size() || quint8(der.at(*at)) != tag)
		return -1;
	qsizetype length = quint8(der.at(*at + 1));
	*at += 2;
	if (length & 0x80) {
		const int count = int(length & 0x7f);
		if (count < 1 || count > 4 || *at + count > der.size())
			return -1;
		length = 0;
		for (int i = 0; i < count; ++i)
			length = (length << 8) | quint8(der.at((*at)++));
	}
	return *at + length <= der.size() ? length : -1;
}

// The mask generation function MGF1 with SHA-1.
QByteArray mask(const QByteArray &seed, qsizetype length)
{
	QByteArray out;
	for (quint32 counter = 0; out.size() < length; ++counter) {
		QByteArray block = seed;
		block.append(char(counter >> 24)).append(char(counter >> 16)).append(char(counter >> 8)).append(char(counter));
		out.append(QCryptographicHash::hash(block, QCryptographicHash::Sha1));
	}
	return out.left(length);
}

} // namespace

QByteArray spiceEncryptTicket(const QByteArray &publicKey, const QByteArray &password)
{
	// SubjectPublicKeyInfo: a sequence of the algorithm (skipped) and a bit string, which
	// holds a sequence of the modulus and the exponent.
	qsizetype at = 0;
	if (derElement(publicKey, &at, 0x30) < 0)
		return {};
	const qsizetype algorithm = derElement(publicKey, &at, 0x30);
	if (algorithm < 0)
		return {};
	at += algorithm;
	if (derElement(publicKey, &at, 0x03) < 1)
		return {};
	++at; // the bit string's count of unused bits
	if (derElement(publicKey, &at, 0x30) < 0)
		return {};
	const qsizetype modulusLength = derElement(publicKey, &at, 0x02);
	if (modulusLength < 0)
		return {};
	QByteArray modulusBytes = publicKey.mid(at, modulusLength);
	at += modulusLength;
	const qsizetype exponentLength = derElement(publicKey, &at, 0x02);
	if (exponentLength < 0)
		return {};
	const QByteArray exponentBytes = publicKey.mid(at, exponentLength);
	while (modulusBytes.startsWith('\0'))
		modulusBytes.remove(0, 1);

	const qsizetype size = modulusBytes.size(); // of the key, in bytes
	constexpr qsizetype kHash = 20;
	const QByteArray message = password + '\0'; // the server reads it as a C string
	if (size < 2 * kHash + 2 + 1 || message.size() > size - 2 * kHash - 2)
		return {};

	// OAEP: the message behind the hash of an empty label and padding, masked with a random
	// seed, and the seed masked with the result.
	QByteArray block = QCryptographicHash::hash(QByteArray(), QCryptographicHash::Sha1);
	block.append(QByteArray(size - 2 * kHash - 2 - message.size(), '\0')).append('\x01').append(message);
	QByteArray seed(kHash, '\0');
	QRandomGenerator::system()->generate(seed.begin(), seed.end());
	const QByteArray blockMask = mask(seed, block.size());
	for (qsizetype i = 0; i < block.size(); ++i)
		block[i] = char(block.at(i) ^ blockMask.at(i));
	const QByteArray seedMask = mask(block, kHash);
	for (qsizetype i = 0; i < kHash; ++i)
		seed[i] = char(seed.at(i) ^ seedMask.at(i));
	const QByteArray encoded = QByteArray(1, '\0') + seed + block;

	// encoded ^ exponent mod modulus.
	const size_t pieces = size_t(size + 3) / 4 + 1;
	const Number modulus = numberFromBytes(modulusBytes, pieces);
	const Number base = numberFromBytes(encoded, pieces);
	Number result(pieces, 0);
	result[0] = 1;
	bool started = false;
	for (const char byte : exponentBytes) {
		for (int bit = 7; bit >= 0; --bit) {
			const bool set = (quint8(byte) >> bit) & 1;
			if (started)
				result = multiply(result, result, modulus);
			if (set) {
				result = multiply(result, base, modulus);
				started = true;
			}
		}
	}
	return bytesFromNumber(result, size);
}

} // namespace kvmux
