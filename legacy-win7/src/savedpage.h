#ifndef SAVEDPAGE_H
#define SAVEDPAGE_H

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QWidget>

class QLabel;
class QListWidget;
class QPushButton;
class QResizeEvent;

class ApiClient;

// «Избранное» — personal forwarding area, not an archive. The page always
// shows the retention warning: saved files are never protected from cleanup.
class SavedPage : public QWidget
{
    Q_OBJECT

public:
    explicit SavedPage(ApiClient *api, QWidget *parent = nullptr);

    void start();
    void stop();
    void refresh();

signals:
    void backRequested();
    void openChatRequested(const QString &chatId);
    void statusMessage(const QString &message, int timeoutMs);

protected:
    void resizeEvent(QResizeEvent *event) override;

private:
    void setupUi();
    void populate();
    QJsonObject selectedItem() const;
    void updateButtons();
    void openSelectedChat();
    void downloadSelected();
    void removeSelected();

    ApiClient *m_api;
    QList<QJsonObject> m_items;
    QHash<QString, QJsonObject> m_itemsById;

    QLabel *m_warningLabel;
    QListWidget *m_list;
    QPushButton *m_openButton;
    QPushButton *m_downloadButton;
    QPushButton *m_removeButton;
};

#endif // SAVEDPAGE_H
