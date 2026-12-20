// SPDX-License-Identifier: Apache-2.0
#include "core/secretstore.h"

#include <keychain.h>

namespace kvmux {

namespace {
const QString kService = QStringLiteral("kvmux");
}

void SecretStore::read(const QString &deviceId, ReadResult result)
{
	auto *job = new QKeychain::ReadPasswordJob(kService, this); // deletes itself when finished
	job->setKey(deviceId);
	connect(job, &QKeychain::Job::finished, this, [job, result] {
		if (job->error() == QKeychain::NoError)
			result(true, job->textData(), {});
		else
			result(false, {}, job->error() == QKeychain::EntryNotFound ? QString() : job->errorString());
	});
	job->start();
}

void SecretStore::write(const QString &deviceId, const QString &password, WriteResult result)
{
	auto *job = new QKeychain::WritePasswordJob(kService, this);
	job->setKey(deviceId);
	job->setTextData(password);
	connect(job, &QKeychain::Job::finished, this, [job, result] {
		if (result)
			result(job->error() == QKeychain::NoError ? QString() : job->errorString());
	});
	job->start();
}

void SecretStore::remove(const QString &deviceId, WriteResult result)
{
	auto *job = new QKeychain::DeletePasswordJob(kService, this);
	job->setKey(deviceId);
	connect(job, &QKeychain::Job::finished, this, [job, result] {
		if (result)
			result(job->error() == QKeychain::NoError || job->error() == QKeychain::EntryNotFound ? QString() : job->errorString());
	});
	job->start();
}

} // namespace kvmux
