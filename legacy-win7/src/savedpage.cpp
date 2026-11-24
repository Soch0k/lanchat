#include "savedpage.h"

#include "apiclient.h"
#include "format.h"

#include <QAbstractItemView>
#include <QColor>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFont>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QResizeEvent>
#include <QStandardPaths>
#include <QStringList>
#include <QTimer>
#include <QVBoxLayout>

namespace {
const int kSavedIdRole = Qt::UserRole;
}

SavedPage::SavedPage(ApiClient *api, QWidget *parent)
    : QWidget(parent)
    , m_api(api)
    , m_warningLabel(nullptr)
    , m_list(nullptr)
    , m_openButton(nullptr)
    , m_downloadButton(nullptr)
    , m_removeButton(nullptr)
{
    setObjectName(QStringLiteral("savedPage"));
    setupUi();

    connect(m_api, &ApiClient::savedItemsReceived, this,
            [this](const QJsonArray &items, bool, const QString &,
                   const QString &notice) {
        QList<QJsonObject> received;
        m_itemsById.clear();
        for (const QJsonValue &value : items) {
            const QJsonObject item = value.toObject();
            const QString id = item.value(QStringLiteral("id")).toString();
            if (id.isEmpty())
                continue;
            received.append(item);
            m_itemsById.insert(id, item);
        }
        m_items = received;
        if (!notice.trimmed().isEmpty())
            m_warningLabel->setText(notice);
        populate();
        updateButtons();
    });
    connect(m_api, &ApiClient::savedFailed, this, [this](const QString &message) {
        emit statusMessage(message, 8000);
    });
    connect(m_api, &ApiClient::savedRemoved, this, [this](const QString &savedId) {
        m_itemsById.remove(savedId);
        for (int i = m_items.size() - 1; i >= 0; --i) {
            if (m_items[i].value(QStringLiteral("id")).toString() == savedId)
                m_items.removeAt(i);
        }
        populate();
        updateButtons();
        emit statusMessage(QStringLiteral("Удалено из «Избранного»."), 4000);
    });
    connect(m_api, &ApiClient::downloadProgress, this,
            [this](const QString &, const QString &, qint64 received, qint64 total) {
        if (!isVisible())
            return;
        if (total > 0) {
            emit statusMessage(QStringLiteral("Скачивание: %1%")
                               .arg(int(received * 100 / total)), 2000);
        }
    });
    connect(m_api, &ApiClient::downloadFinished, this,
            [this](const QString &, const QString &, const QString &path) {
        if (!isVisible())
            return;
        emit statusMessage(QStringLiteral("Файл сохранён: %1").arg(path), 8000);
    });
    connect(m_api, &ApiClient::downloadFailed, this,
            [this](const QString &, const QString &, const QString &message,
                   const QString &) {
        if (!isVisible())
            return;
        emit statusMessage(message, 8000);
        QMessageBox::warning(this, QStringLiteral("Скачивание"), message);
    });
}

void SavedPage::setupUi()
{
    setStyleSheet(QStringLiteral(
        "QWidget#savedPage { background: #ffffff; }"
        "QFrame#savedHeader { background: #1f3b57; }"
        "QLabel#savedTitle { color: #ffffff; font-size: 15pt; font-weight: 600; }"
        "QLabel#savedSubtitle { color: #b7cee2; }"
        "QLabel#savedWarning { background: #fff4d6; color: #6b4f00;"
        "  border: 1px solid #e8c66a; border-radius: 4px; padding: 8px; }"
        "QListWidget#savedList { border: none; background: #ffffff; }"
        "QListWidget#savedList::item { border-bottom: 1px solid #e1e7ee; }"
        "QListWidget#savedList::item:selected { background: #d7e7f5; }"
        "QPushButton { border: 1px solid #b9c6d3; border-radius: 4px;"
        "  padding: 4px 12px; background: #ffffff; color: #22313f; }"
        "QPushButton:hover { background: #eef4fa; }"
        "QPushButton:disabled { color: #9aa8b5; background: #f2f4f6; }"));

    QVBoxLayout *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    QFrame *header = new QFrame(this);
    header->setObjectName(QStringLiteral("savedHeader"));
    QVBoxLayout *headerLayout = new QVBoxLayout(header);
    headerLayout->setContentsMargins(16, 10, 16, 10);
    headerLayout->setSpacing(2);
    QLabel *title = new QLabel(QStringLiteral("Избранное"), header);
    title->setObjectName(QStringLiteral("savedTitle"));
    QLabel *subtitle = new QLabel(
                QStringLiteral("Личные сохранённые сообщения и файлы. "
                               "Это не архив."), header);
    subtitle->setObjectName(QStringLiteral("savedSubtitle"));
    headerLayout->addWidget(title);
    headerLayout->addWidget(subtitle);
    layout->addWidget(header);

    QWidget *body = new QWidget(this);
    QVBoxLayout *bodyLayout = new QVBoxLayout(body);
    bodyLayout->setContentsMargins(16, 12, 16, 12);
    bodyLayout->setSpacing(8);

    m_warningLabel = new QLabel(
                QStringLiteral("Сервис для пересылки, не для хранения. "
                               "Файлы могут быть удалены автоочисткой."), body);
    m_warningLabel->setObjectName(QStringLiteral("savedWarning"));
    m_warningLabel->setTextFormat(Qt::PlainText);
    m_warningLabel->setWordWrap(true);
    bodyLayout->addWidget(m_warningLabel);

    QHBoxLayout *actions = new QHBoxLayout;
    QPushButton *back = new QPushButton(QStringLiteral("← К чатам"), body);
    QPushButton *refresh = new QPushButton(QStringLiteral("Обновить"), body);
    m_openButton = new QPushButton(QStringLiteral("Открыть чат"), body);
    m_downloadButton = new QPushButton(QStringLiteral("Скачать"), body);
    m_removeButton = new QPushButton(QStringLiteral("Убрать из «Избранного»"), body);
    actions->addWidget(back);
    actions->addWidget(refresh);
    actions->addStretch(1);
    actions->addWidget(m_openButton);
    actions->addWidget(m_downloadButton);
    actions->addWidget(m_removeButton);
    bodyLayout->addLayout(actions);

    m_list = new QListWidget(body);
    m_list->setObjectName(QStringLiteral("savedList"));
    m_list->setSelectionMode(QAbstractItemView::SingleSelection);
    m_list->setUniformItemSizes(true);
    m_list->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    bodyLayout->addWidget(m_list, 1);
    layout->addWidget(body, 1);

    connect(back, &QPushButton::clicked, this, &SavedPage::backRequested);
    connect(refresh, &QPushButton::clicked, this, &SavedPage::refresh);
    connect(m_openButton, &QPushButton::clicked,
            this, &SavedPage::openSelectedChat);
    connect(m_downloadButton, &QPushButton::clicked,
            this, &SavedPage::downloadSelected);
    connect(m_removeButton, &QPushButton::clicked,
            this, &SavedPage::removeSelected);
    connect(m_list, &QListWidget::itemSelectionChanged,
            this, &SavedPage::updateButtons);
    connect(m_list, &QListWidget::itemDoubleClicked, this,
            [this](QListWidgetItem *) { openSelectedChat(); });

    updateButtons();
}

void SavedPage::start()
{
    m_items.clear();
    m_itemsById.clear();
    populate();
    refresh();
}

void SavedPage::stop()
{
    m_items.clear();
    m_itemsById.clear();
    m_list->clear();
    updateButtons();
}

void SavedPage::refresh()
{
    m_api->listSaved(50);
}

void SavedPage::populate()
{
    m_list->clear();
    for (const QJsonObject &item : m_items) {
        const QString savedId = item.value(QStringLiteral("id")).toString();
        const QJsonObject message = item.value(QStringLiteral("message")).toObject();
        const QJsonObject attachment = item.value(QStringLiteral("attachment")).toObject();

        QListWidgetItem *listItem = new QListWidgetItem(m_list);
        listItem->setData(kSavedIdRole, savedId);
        listItem->setSizeHint(QSize(qMax(400, m_list->viewport()->width()), 64));

        QWidget *row = new QWidget;
        row->setAttribute(Qt::WA_TransparentForMouseEvents);
        QHBoxLayout *rowLayout = new QHBoxLayout(row);
        rowLayout->setContentsMargins(10, 6, 10, 6);
        rowLayout->setSpacing(8);
        QVBoxLayout *texts = new QVBoxLayout;
        texts->setSpacing(2);

        QString titleText;
        QString subtitle;
        if (!attachment.isEmpty()) {
            titleText = Format::attachmentName(attachment);
            subtitle = Format::attachmentMeta(attachment);
        }
        const QString messageText =
                message.value(QStringLiteral("text")).toString().simplified();
        if (!messageText.isEmpty()) {
            if (!titleText.isEmpty())
                subtitle = QStringLiteral("%1 · %2").arg(titleText, subtitle);
            titleText = messageText;
        }
        if (titleText.isEmpty())
            titleText = QStringLiteral("Сохранённый элемент");
        if (titleText.size() > 140)
            titleText = titleText.left(137) + QStringLiteral("...");

        QLabel *title = new QLabel(titleText, row);
        title->setAttribute(Qt::WA_TransparentForMouseEvents);
        title->setTextFormat(Qt::PlainText);
        QFont font = title->font();
        font.setBold(true);
        title->setFont(font);
        title->setTextFormat(Qt::PlainText);
        QLabel *details = new QLabel(row);
        details->setAttribute(Qt::WA_TransparentForMouseEvents);
        details->setStyleSheet(QStringLiteral("color: #667786; font-size: 8.5pt;"));
        details->setTextFormat(Qt::PlainText);
        const QString created = Format::dateTime(
                    item.value(QStringLiteral("created_at")).toString());
        QStringList detailsParts;
        if (!subtitle.isEmpty())
            detailsParts.append(subtitle);
        if (!created.isEmpty())
            detailsParts.append(created);
        detailsParts.append(QStringLiteral("не защищено от автоочистки"));
        details->setText(detailsParts.join(QStringLiteral(" · ")));
        texts->addWidget(title);
        texts->addWidget(details);
        rowLayout->addLayout(texts, 1);

        if (attachment.isEmpty()) {
            QLabel *type = new QLabel(QStringLiteral("текст"), row);
            type->setStyleSheet(QStringLiteral("color: #7b8b9a;"));
            rowLayout->addWidget(type);
        } else {
            QLabel *type = new QLabel(QStringLiteral("файл"), row);
            type->setStyleSheet(QStringLiteral("color: #7b8b9a;"));
            rowLayout->addWidget(type);
        }
        row->setStyleSheet(QStringLiteral("background: transparent;"));
        m_list->setItemWidget(listItem, row);
    }

    if (m_items.isEmpty()) {
        QListWidgetItem *empty = new QListWidgetItem(
                    QStringLiteral("Пока ничего не сохранено."), m_list);
        empty->setFlags(Qt::NoItemFlags);
        empty->setForeground(QColor(QStringLiteral("#7b8b9a")));
    }
}

QJsonObject SavedPage::selectedItem() const
{
    QListWidgetItem *item = m_list->currentItem();
    if (!item)
        return QJsonObject();
    return m_itemsById.value(item->data(kSavedIdRole).toString());
}

void SavedPage::updateButtons()
{
    const QJsonObject item = selectedItem();
    const QJsonObject message = item.value(QStringLiteral("message")).toObject();
    const QJsonObject attachment = item.value(QStringLiteral("attachment")).toObject();
    const QString chatId = message.value(QStringLiteral("chat_id")).toString();
    m_openButton->setEnabled(!chatId.isEmpty());
    m_downloadButton->setEnabled(!attachment.isEmpty()
                                 && attachment.value(QStringLiteral("deleted_at"))
                                    .toString().isEmpty());
    m_removeButton->setEnabled(!item.isEmpty());
}

void SavedPage::openSelectedChat()
{
    const QJsonObject item = selectedItem();
    const QJsonObject message = item.value(QStringLiteral("message")).toObject();
    const QString chatId = message.value(QStringLiteral("chat_id")).toString();
    if (chatId.isEmpty()) {
        emit statusMessage(QStringLiteral("Для этого элемента исходный чат недоступен."),
                           5000);
        return;
    }
    emit openChatRequested(chatId);
}

void SavedPage::downloadSelected()
{
    const QJsonObject item = selectedItem();
    const QJsonObject attachment = item.value(QStringLiteral("attachment")).toObject();
    if (attachment.isEmpty())
        return;
    if (!attachment.value(QStringLiteral("deleted_at")).toString().isEmpty()) {
        QMessageBox::information(this, QStringLiteral("Файл"),
                                 QStringLiteral("Файл удалён автоочисткой."));
        return;
    }
    QString name = QFileInfo(Format::attachmentName(attachment)).fileName();
    if (name.isEmpty())
        name = QStringLiteral("file");
    QString directory = QStandardPaths::writableLocation(
                QStandardPaths::DocumentsLocation);
    if (directory.isEmpty())
        directory = QDir::homePath();
    const QString path = QFileDialog::getSaveFileName(
                this, QStringLiteral("Сохранить файл"),
                QDir(directory).filePath(name));
    if (path.isEmpty())
        return;
    m_api->downloadFile(attachment.value(QStringLiteral("id")).toString(), path);
    emit statusMessage(QStringLiteral("Скачивание файла…"), 3000);
}

void SavedPage::removeSelected()
{
    const QJsonObject item = selectedItem();
    const QString savedId = item.value(QStringLiteral("id")).toString();
    if (savedId.isEmpty())
        return;
    const QMessageBox::StandardButton answer = QMessageBox::question(
                this, QStringLiteral("Избранное"),
                QStringLiteral("Убрать элемент из «Избранного»? Исходное сообщение "
                               "и файл в чате не удаляются."),
                QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    if (answer != QMessageBox::Yes)
        return;
    m_api->unsave(savedId);
}

void SavedPage::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    QTimer::singleShot(0, this, [this]() {
        const int width = qMax(400, m_list->viewport()->width());
        for (int i = 0; i < m_list->count(); ++i) {
            QListWidgetItem *item = m_list->item(i);
            if (item && item->flags() != Qt::NoItemFlags)
                item->setSizeHint(QSize(width, 64));
        }
    });
}
