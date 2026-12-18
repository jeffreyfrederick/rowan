#include "SecretStore.h"

#include <QObject>

#include <qtkeychain/keychain.h>

namespace rowan::secrets {
namespace {

const QString kService = QStringLiteral("Rowan");

}  // namespace

void write(const QString& profileId, const QString& password, Done done) {
    auto* job = new QKeychain::WritePasswordJob(kService);
    job->setKey(profileId);
    job->setTextData(password);
    QObject::connect(job, &QKeychain::Job::finished, job, [done = std::move(done)](QKeychain::Job* j) {
        if (done) done(j->error() == QKeychain::NoError, j->errorString());
    });
    job->start();
}

void read(const QString& profileId, Loaded loaded) {
    auto* job = new QKeychain::ReadPasswordJob(kService);
    job->setKey(profileId);
    QObject::connect(job, &QKeychain::Job::finished, job, [loaded = std::move(loaded)](QKeychain::Job* j) {
        const auto* readJob = static_cast<QKeychain::ReadPasswordJob*>(j);
        // A profile with no saved password is normal, e.g. trust auth.
        const bool failed = j->error() != QKeychain::NoError && j->error() != QKeychain::EntryNotFound;
        loaded(readJob->textData(), failed ? j->errorString() : QString());
    });
    job->start();
}

void remove(const QString& profileId, Done done) {
    auto* job = new QKeychain::DeletePasswordJob(kService);
    job->setKey(profileId);
    QObject::connect(job, &QKeychain::Job::finished, job, [done = std::move(done)](QKeychain::Job* j) {
        const bool ok = j->error() == QKeychain::NoError || j->error() == QKeychain::EntryNotFound;
        if (done) done(ok, j->errorString());
    });
    job->start();
}

}  // namespace rowan::secrets
