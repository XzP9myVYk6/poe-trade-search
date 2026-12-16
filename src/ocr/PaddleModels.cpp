// SPDX-License-Identifier: GPL-3.0-or-later
#include "ocr/PaddleModels.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSaveFile>

namespace pts {
namespace {

struct ModelFile {
    const char* name;
    const char* url;
    qint64 size;
    const char* sha256;
};

// 리비전(커밋)을 고정해서 같은 파일만 받음. 올릴 땐 크기/sha256 도 같이 바꿈 (Apache-2.0, PaddlePaddle)
constexpr ModelFile kFiles[] = {
    {"det.onnx",
     "https://huggingface.co/PaddlePaddle/PP-OCRv5_mobile_det_onnx/resolve/e6f4fa85f00e168c862bc462aebca69eef9b3d3d/inference.onnx",
     4826518, "a431985659dc921974177a95adcfbb90fd9e51989a5e04d70d0b75f597b6e61d"},
    {"rec.onnx",
     "https://huggingface.co/PaddlePaddle/korean_PP-OCRv5_mobile_rec_onnx/resolve/5c6f574b8e2230adf4287b33e736d71b9fabd28e/"
     "inference.onnx",
     13418787, "92f0b7785e64fc9090106a241cf4c1eb97472824558272751b88a2a4476d3a08"},
};
constexpr int kFileCount = sizeof(kFiles) / sizeof(kFiles[0]);

bool verifyFile(const QString& path, const ModelFile& f)
{
    const QFileInfo fi(path);
    if (!fi.isFile() || fi.size() != f.size)
        return false;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return false;
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (!hash.addData(&file))
        return false;
    return hash.result().toHex() == QByteArray(f.sha256);
}

} // namespace

PaddleModels::PaddleModels(const QString& dir, QObject* parent) : QObject(parent), m_dir(dir) {}

PaddleModels::~PaddleModels()
{
    if (m_reply) {
        m_reply->disconnect(this);
        m_reply->abort();
    }
    if (m_file) {
        m_file->cancelWriting();
        m_file.reset();
    }
}

qint64 PaddleModels::totalBytes()
{
    qint64 total = 0;
    for (const ModelFile& f : kFiles)
        total += f.size;
    return total;
}

bool PaddleModels::ready() const
{
    const QDir dir(m_dir);
    for (const ModelFile& f : kFiles) {
        if (!verifyFile(dir.filePath(QLatin1String(f.name)), f))
            return false;
    }
    return true;
}

void PaddleModels::download()
{
    if (m_reply)
        return;
    if (!QDir().mkpath(m_dir)) {
        emit finished(false, QStringLiteral("폴더를 만들지 못했습니다: %1").arg(m_dir));
        return;
    }
    if (!m_network)
        m_network = new QNetworkAccessManager(this);
    m_index = 0;
    m_doneBytes = 0;
    next();
}

void PaddleModels::fail(const QString& error)
{
    if (m_file)
        m_file->cancelWriting();
    m_file.reset();
    emit finished(false, error);
}

void PaddleModels::next()
{
    const QDir dir(m_dir);
    // 이미 받은 파일이 크기와 체크섬까지 맞으면 건너뜀
    while (m_index < kFileCount && verifyFile(dir.filePath(QLatin1String(kFiles[m_index].name)), kFiles[m_index])) {
        m_doneBytes += kFiles[m_index].size;
        ++m_index;
    }
    if (m_index >= kFileCount) {
        emit finished(true, {});
        return;
    }
    const ModelFile& f = kFiles[m_index];
    m_file = std::make_unique<QSaveFile>(dir.filePath(QLatin1String(f.name)));
    if (!m_file->open(QIODevice::WriteOnly)) {
        fail(QStringLiteral("파일을 쓰지 못했습니다: %1").arg(m_file->errorString()));
        return;
    }
    m_hash.reset();
    QNetworkRequest request(QUrl(QString::fromLatin1(f.url)));
    request.setHeader(QNetworkRequest::UserAgentHeader,
                      QStringLiteral("PoeTradeSearch/%1 (https://github.com/%2)")
                          .arg(QStringLiteral(PTS_VERSION), QStringLiteral(PTS_HOMEPAGE_REPO)));
    request.setTransferTimeout(30000); // 30초 동안 아무것도 안 오면 끊음
    QNetworkReply* reply = m_network->get(request);
    m_reply = reply;
    connect(reply, &QNetworkReply::readyRead, this, [this, reply, size = f.size] {
        const QByteArray chunk = reply->readAll();
        m_hash.addData(chunk);
        if (!m_file || m_file->write(chunk) != chunk.size() || m_file->pos() > size) {
            reply->abort(); // 쓰기 실패이거나 예상보다 큼 -> finished 에서 실패 처리
            return;
        }
        emit progress(m_doneBytes + m_file->pos(), totalBytes());
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply, index = m_index] {
        const ModelFile& f = kFiles[index];
        reply->deleteLater();
        m_reply.clear();
        if (!m_file)
            return;
        if (reply->error() != QNetworkReply::NoError || m_file->pos() != f.size) {
            const QString why = reply->error() != QNetworkReply::NoError ? reply->errorString()
                                                                          : QStringLiteral("크기가 다릅니다 (%1 / %2)")
                                                                                .arg(m_file->pos())
                                                                                .arg(f.size);
            fail(QStringLiteral("PaddleOCR 모델(%1)을 받지 못했습니다: %2").arg(QLatin1String(f.name), why));
            return;
        }
        if (m_hash.result().toHex() != QByteArray(f.sha256)) {
            fail(QStringLiteral("PaddleOCR 모델(%1) 체크섬이 맞지 않습니다.").arg(QLatin1String(f.name)));
            return;
        }
        if (!m_file->commit()) {
            const QString err = m_file->errorString();
            m_file.reset();
            emit finished(false, QStringLiteral("파일을 저장하지 못했습니다: %1").arg(err));
            return;
        }
        m_file.reset();
        m_doneBytes += f.size;
        ++m_index;
        next();
    });
}

} // namespace pts
