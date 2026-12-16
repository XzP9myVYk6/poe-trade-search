// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QCryptographicHash>
#include <QObject>
#include <QPointer>
#include <QString>

#include <memory>

class QNetworkAccessManager;
class QNetworkReply;
class QSaveFile;

namespace pts {

// PaddleOCR 모델 (det.onnx, rec.onnx, 약 18MB) 을 처음 쓸 때 Hugging Face 에서 고정 리비전으로 받아 sha256 을 확인하고 저장.
// 인식 사전(rec_dict)은 앱 리소스에 들어 있어서 받지 않음
class PaddleModels : public QObject {
    Q_OBJECT
public:
    explicit PaddleModels(const QString& dir, QObject* parent = nullptr);
    ~PaddleModels() override;

    QString dir() const { return m_dir; }
    bool ready() const; // 파일이 다 있고 크기·sha256 이 맞음
    bool isDownloading() const { return !m_reply.isNull(); }
    void download();    // 받는 중이면 무시. 끝나면 finished
    static qint64 totalBytes();

signals:
    void progress(qint64 received, qint64 total);
    void finished(bool ok, const QString& error);

private:
    void next();
    void fail(const QString& error);

    QString m_dir;
    QNetworkAccessManager* m_network = nullptr;
    QPointer<QNetworkReply> m_reply;
    std::unique_ptr<QSaveFile> m_file;
    QCryptographicHash m_hash{QCryptographicHash::Sha256};
    int m_index = 0;
    qint64 m_doneBytes = 0; // 앞서 끝난 파일 크기 합
};

} // namespace pts
