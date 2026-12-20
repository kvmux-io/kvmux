// SPDX-License-Identifier: Apache-2.0
#include "core/rfb/applelogin.h"

#include <QCryptographicHash>
#include <QRandomGenerator>

#include <cstring>
#include <vector>

extern "C" {
#include <libavutil/aes.h>
#include <libavutil/mem.h>
}

namespace kvmux {

namespace {

// Whole numbers of a fixed length, least significant 32 bits first.
using Number = std::vector<quint32>;

Number fromBytes(const QByteArray &bigEndian, size_t limbs)
{
	Number number(limbs, 0);
	for (qsizetype i = 0; i < bigEndian.size(); ++i) {
		const size_t fromEnd = size_t(bigEndian.size() - 1 - i);
		if (fromEnd / 4 < limbs)
			number[fromEnd / 4] |= quint32(uchar(bigEndian.at(i))) << (8 * (fromEnd % 4));
	}
	return number;
}

QByteArray toBytes(const Number &number, qsizetype length)
{
	QByteArray bytes(length, '\0');
	for (qsizetype i = 0; i < length; ++i) {
		const size_t fromEnd = size_t(length - 1 - i);
		if (fromEnd / 4 < number.size())
			bytes[i] = char(number[fromEnd / 4] >> (8 * (fromEnd % 4)));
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

// Powers modulo an odd number, by Montgomery's multiplication: numbers are kept multiplied by
// R = 2^(32 * limbs), which turns each reduction into shifts.
class Modulus {
public:
	explicit Modulus(const Number &modulus) : m(modulus), n(modulus.size())
	{
		// -1 / m modulo 2^32, by Newton's steps: each doubles the correct bits.
		quint32 inverse = 1;
		for (int i = 0; i < 5; ++i)
			inverse *= 2 - m[0] * inverse;
		negInverse = 0 - inverse;
		// R * R modulo m: 1, doubled 2 * 32 * limbs times.
		rr.assign(n, 0);
		rr[0] = 1;
		for (size_t i = 0; i < 64 * n; ++i) {
			const bool carry = rr[n - 1] >> 31;
			for (size_t j = n; j-- > 1;)
				rr[j] = (rr[j] << 1) | (rr[j - 1] >> 31);
			rr[0] <<= 1;
			if (carry || atLeast(rr, m))
				subtract(rr, m);
		}
	}

	// base ^ exponent modulo m; base is below m.
	Number power(const Number &base, const Number &exponent) const
	{
		Number one(n, 0);
		one[0] = 1;
		const Number x = multiply(base, rr);
		Number result = multiply(one, rr);
		for (size_t i = exponent.size() * 32; i-- > 0;) {
			result = multiply(result, result);
			if ((exponent[i / 32] >> (i % 32)) & 1)
				result = multiply(result, x);
		}
		return multiply(result, one);
	}

private:
	// a * b / R modulo m.
	Number multiply(const Number &a, const Number &b) const
	{
		Number t(n + 2, 0);
		for (size_t i = 0; i < n; ++i) {
			quint64 carry = 0;
			for (size_t j = 0; j < n; ++j) {
				const quint64 sum = t[j] + quint64(a[j]) * b[i] + carry;
				t[j] = quint32(sum);
				carry = sum >> 32;
			}
			quint64 sum = quint64(t[n]) + carry;
			t[n] = quint32(sum);
			t[n + 1] = quint32(sum >> 32);

			const quint32 q = t[0] * negInverse;
			sum = t[0] + quint64(q) * m[0];
			carry = sum >> 32;
			for (size_t j = 1; j < n; ++j) {
				sum = t[j] + quint64(q) * m[j] + carry;
				t[j - 1] = quint32(sum);
				carry = sum >> 32;
			}
			sum = quint64(t[n]) + carry;
			t[n - 1] = quint32(sum);
			t[n] = t[n + 1] + quint32(sum >> 32);
		}
		const bool over = t[n] != 0;
		t.resize(n);
		if (over || atLeast(t, m))
			subtract(t, m);
		return t;
	}

	Number m, rr;
	size_t n;
	quint32 negInverse = 0;
};

// One of the two 64-byte fields: the text, a zero, and random bytes after it.
void putField(uchar *field, const QString &text)
{
	QRandomGenerator::system()->fillRange(reinterpret_cast<quint32 *>(field), 16);
	const QByteArray bytes = text.toUtf8().left(63);
	std::memcpy(field, bytes.constData(), size_t(bytes.size()));
	field[bytes.size()] = 0;
}

} // namespace

QByteArray appleLoginAnswer(quint16 generator, const QByteArray &prime, const QByteArray &serverKey,
	const QString &user, const QString &password)
{
	const qsizetype length = prime.size();
	if (length < 64 || length > 1024 || length % 4 != 0 || serverKey.size() != length || !(uchar(prime.back()) & 1))
		return {};
	const size_t limbs = size_t(length / 4);
	const Number p = fromBytes(prime, limbs), theirs = fromBytes(serverKey, limbs);
	Number g(limbs, 0);
	g[0] = generator;
	if (atLeast(theirs, p) || atLeast(g, p) || generator < 2)
		return {};

	// This side's secret number, new for every login, and the two powers made with it.
	Number secret(limbs);
	QRandomGenerator::system()->fillRange(secret.data(), qsizetype(limbs));
	const Modulus modulus(p);
	const QByteArray publicKey = toBytes(modulus.power(g, secret), length);
	const QByteArray shared = toBytes(modulus.power(theirs, secret), length);
	std::fill(secret.begin(), secret.end(), 0);

	// The key is the MD5 of the shared number; the name and the password go through AES-128,
	// each 16-byte block on its own.
	const QByteArray key = QCryptographicHash::hash(shared, QCryptographicHash::Md5);
	alignas(4) uchar plain[128];
	putField(plain, user);
	putField(plain + 64, password);
	QByteArray answer(128, '\0');
	AVAES *aes = av_aes_alloc();
	if (!aes)
		return {};
	av_aes_init(aes, reinterpret_cast<const uint8_t *>(key.constData()), 128, 0);
	av_aes_crypt(aes, reinterpret_cast<uint8_t *>(answer.data()), plain, 8, nullptr, 0);
	av_free(aes);
	std::memset(plain, 0, sizeof plain);
	return answer + publicKey;
}

} // namespace kvmux
