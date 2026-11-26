#include "adminpage.h"

#include "adminutils.h"
#include "apiclient.h"

#include <QAbstractItemView>
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QColor>
#include <QComboBox>
#include <QDateTime>
#include <QDateTimeEdit>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QFrame>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStringList>
#include <QTabWidget>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QTimer>
#include <QVBoxLayout>

namespace {

constexpr qint64 kGiB = 1024LL * 1024LL * 1024LL;

QString dashIfEmpty(const QString &text)
{
    const QString trimmed = text.trimmed();
    return trimmed.isEmpty() ? QStringLiteral("—") : trimmed;
}

QString formatServerTime(const QString &raw)
{
    if (raw.trimmed().isEmpty()) {
        return QStringLiteral("—");
    }
    QDateTime dateTime = QDateTime::fromString(raw, Qt::ISODateWithMs);
    if (!dateTime.isValid()) {
        dateTime = QDateTime::fromString(raw, Qt::ISODate);
    }
    if (!dateTime.isValid()) {
        return raw;
    }
    return dateTime.toLocalTime()
        .toString(QStringLiteral("dd.MM.yyyy HH:mm:ss"));
}

QLabel *mutedLabel(const QString &text, QWidget *parent)
{
    auto *label = new QLabel(text, parent);
    label->setWordWrap(true);
    label->setStyleSheet(QStringLiteral("color: palette(text);"));
    return label;
}

QFrame *cardFrame(QWidget *parent)
{
    auto *frame = new QFrame(parent);
    frame->setFrameShape(QFrame::StyledPanel);
    frame->setFrameShadow(QFrame::Plain);
    return frame;
}

bool confirmAction(QWidget *parent, const QString &title,
                   const QString &text, const QString &acceptText)
{
    QMessageBox box(QMessageBox::Question, title, text, QMessageBox::NoButton,
                    parent);
    QPushButton *accept =
        box.addButton(acceptText, QMessageBox::AcceptRole);
    box.addButton(QStringLiteral("Отмена"), QMessageBox::RejectRole);
    box.setDefaultButton(accept);
    box.exec();
    return box.clickedButton() == accept;
}

class OneTimePasswordDialog : public QDialog
{
public:
    OneTimePasswordDialog(const QString &password, const QString &title,
                          QWidget *parent)
        : QDialog(parent)
    {
        setWindowTitle(title);
        setModal(true);
        resize(460, 220);

        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(16, 14, 16, 14);
        layout->setSpacing(10);

        auto *warning = new QLabel(
            QStringLiteral(
                "Пароль показывается <b>один раз</b>. Скопируйте и передайте "
                "сотруднику безопасным каналом. Клиент не сохраняет пароль "
                "и не пишет его в журналы."),
            this);
        warning->setWordWrap(true);
        layout->addWidget(warning);

        auto *passwordEdit = new QLineEdit(password, this);
        passwordEdit->setObjectName(QStringLiteral("adminTemporaryPassword"));
        passwordEdit->setReadOnly(true);
        QFont mono = passwordEdit->font();
        mono.setFamily(QStringLiteral("monospace"));
        mono.setPointSizeF(mono.pointSizeF() + 1.0);
        passwordEdit->setFont(mono);
        layout->addWidget(passwordEdit);

        auto *buttons = new QHBoxLayout;
        auto *copy = new QPushButton(QStringLiteral("Копировать"), this);
        auto *close = new QPushButton(QStringLiteral("Закрыть"), this);
        close->setDefault(true);
        buttons->addWidget(copy);
        buttons->addStretch(1);
        buttons->addWidget(close);
        layout->addLayout(buttons);

        connect(copy, &QPushButton::clicked, this, [password, this]() {
            QApplication::clipboard()->setText(password);
        });
        connect(close, &QPushButton::clicked, this, &QDialog::accept);
    }
};

class AdminUserDialog : public QDialog
{
public:
    AdminUserDialog(const QVector<AdminUser> &users, QWidget *parent)
        : QDialog(parent)
        , m_users(users)
    {
        setWindowTitle(QStringLiteral("Новый сотрудник"));
        setModal(true);
        resize(620, 720);

        auto *outer = new QVBoxLayout(this);
        outer->setContentsMargins(16, 14, 16, 14);
        outer->setSpacing(10);

        m_intro = mutedLabel(QString(), this);
        outer->addWidget(m_intro);

        auto *scroll = new QScrollArea(this);
        scroll->setWidgetResizable(true);
        scroll->setFrameShape(QFrame::NoFrame);
        auto *content = new QWidget(scroll);
        auto *layout = new QVBoxLayout(content);
        layout->setContentsMargins(2, 2, 2, 2);
        layout->setSpacing(10);

        auto *formBox = new QGroupBox(QStringLiteral("Учётные данные"), this);
        auto *form = new QFormLayout(formBox);
        form->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);

        m_fullName = new QLineEdit(formBox);
        m_fullName->setObjectName(QStringLiteral("adminUserFullName"));
        m_fullName->setMaxLength(200);
        form->addRow(QStringLiteral("ФИО *"), m_fullName);

        m_username = new QLineEdit(formBox);
        m_username->setObjectName(QStringLiteral("adminUserUsername"));
        m_username->setPlaceholderText(
            QStringLiteral("латиница, цифры, точка, дефис"));
        form->addRow(QStringLiteral("Логин *"), m_username);

        m_position = new QLineEdit(formBox);
        m_position->setObjectName(QStringLiteral("adminUserPosition"));
        m_position->setMaxLength(200);
        form->addRow(QStringLiteral("Должность"), m_position);

        m_workplace = new QLineEdit(formBox);
        m_workplace->setObjectName(QStringLiteral("adminUserWorkplace"));
        m_workplace->setPlaceholderText(
            QStringLiteral("например, Москва / офис на Ленина"));
        form->addRow(QStringLiteral("Место работы"), m_workplace);

        m_department = new QLineEdit(formBox);
        m_department->setObjectName(QStringLiteral("adminUserDepartment"));
        m_department->setPlaceholderText(
            QStringLiteral("например, Разработка"));
        form->addRow(QStringLiteral("Подразделение"), m_department);

        m_role = new QComboBox(formBox);
        m_role->setObjectName(QStringLiteral("adminUserRole"));
        m_role->addItem(QStringLiteral("Сотрудник"),
                        QStringLiteral("employee"));
        m_role->addItem(QStringLiteral("Руководитель"),
                        QStringLiteral("manager"));
        m_role->addItem(QStringLiteral("Администратор"),
                        QStringLiteral("admin"));
        form->addRow(QStringLiteral("Роль *"), m_role);

        m_manager = new QComboBox(formBox);
        m_manager->setObjectName(QStringLiteral("adminUserManager"));
        form->addRow(QStringLiteral("Руководитель"), m_manager);

        m_email = new QLineEdit(formBox);
        m_email->setObjectName(QStringLiteral("adminUserEmail"));
        m_email->setPlaceholderText(QStringLiteral("name@company.local"));
        form->addRow(QStringLiteral("Email"), m_email);

        m_phone = new QLineEdit(formBox);
        m_phone->setObjectName(QStringLiteral("adminUserPhone"));
        form->addRow(QStringLiteral("Телефон"), m_phone);

        m_status = new QLabel(formBox);
        m_status->setWordWrap(true);
        form->addRow(QStringLiteral("Статус"), m_status);

        layout->addWidget(formBox);

        m_passwordBox = new QGroupBox(
            QStringLiteral("Временный пароль"), this);
        auto *passwordLayout = new QVBoxLayout(m_passwordBox);
        m_generateOnServer = new QCheckBox(
            QStringLiteral("Сгенерировать на сервере и показать один раз"),
            m_passwordBox);
        m_generateOnServer->setObjectName(
            QStringLiteral("adminUserGenerateOnServer"));
        m_generateOnServer->setChecked(true);
        passwordLayout->addWidget(m_generateOnServer);

        auto *passwordRow = new QHBoxLayout;
        m_password = new QLineEdit(m_passwordBox);
        m_password->setObjectName(QStringLiteral("adminUserPassword"));
        m_password->setEchoMode(QLineEdit::Password);
        m_password->setPlaceholderText(
            QStringLiteral("не короче 10 символов"));
        passwordRow->addWidget(m_password, 1);
        m_generateLocal = new QPushButton(
            QStringLiteral("Сгенерировать здесь"), m_passwordBox);
        m_generateLocal->setObjectName(
            QStringLiteral("adminUserGenerateLocal"));
        passwordRow->addWidget(m_generateLocal);
        passwordLayout->addLayout(passwordRow);
        passwordLayout->addWidget(mutedLabel(
            QStringLiteral("При первом входе сотрудник обязан сменить пароль. "
                           "Пароль не сохраняется в клиенте."),
            m_passwordBox));
        layout->addWidget(m_passwordBox);

        auto *rdpBox = new QGroupBox(
            QStringLiteral("RDP (только просмотр)"), this);
        auto *rdpForm = new QFormLayout(rdpBox);
        m_rdpHost = new QLineEdit(rdpBox);
        m_rdpHost->setObjectName(QStringLiteral("adminUserRdpHost"));
        m_rdpHost->setEnabled(false);
        rdpForm->addRow(QStringLiteral("Хост"), m_rdpHost);
        m_rdpPort = new QSpinBox(rdpBox);
        m_rdpPort->setObjectName(QStringLiteral("adminUserRdpPort"));
        m_rdpPort->setRange(1, 65535);
        m_rdpPort->setValue(3389);
        m_rdpPort->setEnabled(false);
        rdpForm->addRow(QStringLiteral("Порт"), m_rdpPort);
        m_rdpEnabled = new QCheckBox(
            QStringLiteral("RDP разрешён пользователем (opt-in)"), rdpBox);
        m_rdpEnabled->setObjectName(QStringLiteral("adminUserRdpEnabled"));
        m_rdpEnabled->setEnabled(false);
        rdpForm->addRow(QString(), m_rdpEnabled);
        rdpForm->addRow(mutedLabel(
            QStringLiteral("RDP-настройки меняет сам сотрудник в своём "
                           "профиле (PATCH /me); администратор не может "
                           "включить их за него."),
            rdpBox));
        layout->addWidget(rdpBox);

        m_error = new QLabel(this);
        m_error->setObjectName(QStringLiteral("adminUserDialogError"));
        m_error->setWordWrap(true);
        m_error->setStyleSheet(QStringLiteral("color: #EF5350;"));
        m_error->hide();
        layout->addWidget(m_error);
        layout->addStretch(1);

        scroll->setWidget(content);
        outer->addWidget(scroll, 1);

        m_buttons = new QDialogButtonBox(
            QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
        m_buttons->button(QDialogButtonBox::Ok)
            ->setText(QStringLiteral("Создать"));
        m_buttons->button(QDialogButtonBox::Cancel)
            ->setText(QStringLiteral("Отмена"));
        outer->addWidget(m_buttons);

        connect(m_buttons, &QDialogButtonBox::accepted, this,
                &AdminUserDialog::validateAndAccept);
        connect(m_buttons, &QDialogButtonBox::rejected, this,
                &QDialog::reject);
        connect(m_generateOnServer, &QCheckBox::toggled, this,
                [this](bool enabled) {
                    m_password->setEnabled(!enabled);
                    m_generateLocal->setEnabled(!enabled);
                });
        connect(m_generateLocal, &QPushButton::clicked, this, [this]() {
            m_generateOnServer->setChecked(false);
            m_password->setText(AdminRules::generateTemporaryPassword());
            m_password->setFocus();
            m_password->selectAll();
        });

        populateManagers(QString(), QString());
        setCreateMode();
    }

    void setCreateMode()
    {
        m_editMode = false;
        m_current = AdminUser();
        setWindowTitle(QStringLiteral("Новый сотрудник"));
        m_intro->setText(QStringLiteral(
            "Заполните карточку. Пароль будет показан один раз после "
            "создания; сотрудник сменит его при первом входе."));
        m_username->setReadOnly(false);
        m_username->clear();
        m_fullName->clear();
        m_position->clear();
        m_workplace->clear();
        m_department->clear();
        m_email->clear();
        m_phone->clear();
        m_role->setCurrentIndex(m_role->findData(QStringLiteral("employee")));
        m_status->setText(QStringLiteral("Активен (после создания)"));
        m_passwordBox->show();
        m_password->clear();
        m_generateOnServer->setChecked(true);
        m_rdpHost->clear();
        m_rdpPort->setValue(3389);
        m_rdpEnabled->setChecked(false);
        m_buttons->button(QDialogButtonBox::Ok)
            ->setText(QStringLiteral("Создать"));
        m_error->hide();
        populateManagers(QString(), QString());
    }

    void setEditUser(const AdminUser &user)
    {
        m_editMode = true;
        m_current = user;
        setWindowTitle(QStringLiteral("Сотрудник: %1").arg(user.displayName()));
        m_intro->setText(QStringLiteral(
            "Измените разрешённые поля. Логин не меняется; статус "
            "переключается кнопкой «Отключить/Включить» в списке."));
        m_username->setText(user.username);
        m_username->setReadOnly(true);
        m_fullName->setText(user.fullName);
        m_position->setText(user.position);
        m_workplace->setText(user.workplaceName.isEmpty()
                                 ? user.workplaceId
                                 : user.workplaceName);
        m_department->setText(user.departmentName.isEmpty()
                                  ? user.departmentId
                                  : user.departmentName);
        m_email->setText(user.email);
        m_phone->setText(user.phone);
        const int roleIndex = m_role->findData(user.role);
        if (roleIndex >= 0) {
            m_role->setCurrentIndex(roleIndex);
        }
        m_status->setText(AdminRules::statusLabel(user.status));
        m_passwordBox->hide();
        m_password->clear();
        m_rdpHost->setText(user.rdpHost);
        m_rdpPort->setValue(user.rdpPort > 0 ? user.rdpPort : 3389);
        m_rdpEnabled->setChecked(user.rdpEnabled);
        m_buttons->button(QDialogButtonBox::Ok)
            ->setText(QStringLiteral("Сохранить"));
        m_error->hide();
        populateManagers(user.id, user.managerId);
    }

    AdminUserDraft draft() const
    {
        AdminUserDraft draft;
        draft.username = m_username->text().trimmed();
        draft.fullName = m_fullName->text().trimmed();
        draft.position = m_position->text().trimmed();
        draft.workplace = m_workplace->text().trimmed();
        draft.department = m_department->text().trimmed();
        draft.role = m_role->currentData().toString();
        draft.managerId = m_manager->currentData().toString();
        draft.email = m_email->text().trimmed();
        draft.phone = m_phone->text().trimmed();
        return draft;
    }

    bool generatePassword() const
    {
        return !m_editMode && m_generateOnServer->isChecked();
    }

    QString manualPassword() const
    {
        return (!m_editMode && !m_generateOnServer->isChecked())
            ? m_password->text()
            : QString();
    }

    void setBusy(bool busy)
    {
        m_buttons->button(QDialogButtonBox::Ok)->setEnabled(!busy);
        m_buttons->button(QDialogButtonBox::Cancel)->setEnabled(!busy);
    }

    void showError(const QString &message)
    {
        m_error->setText(message);
        m_error->setVisible(!message.isEmpty());
    }

private:
    void populateManagers(const QString &excludeId,
                          const QString &currentManagerId)
    {
        const QSignalBlocker blocker(m_manager);
        m_manager->clear();
        m_manager->addItem(QStringLiteral("— не указан —"), QString());
        bool foundCurrent = currentManagerId.isEmpty();
        for (const AdminUser &user : m_users) {
            if (user.id == excludeId || !user.isValid()) {
                continue;
            }
            m_manager->addItem(
                QStringLiteral("%1 (%2)")
                    .arg(user.displayName(), user.username),
                user.id);
            if (user.id == currentManagerId) {
                foundCurrent = true;
            }
        }
        if (!foundCurrent) {
            m_manager->addItem(
                QStringLiteral("Текущий руководитель: %1")
                    .arg(currentManagerId),
                currentManagerId);
        }
        if (!currentManagerId.isEmpty()) {
            const int index = m_manager->findData(currentManagerId);
            if (index >= 0) {
                m_manager->setCurrentIndex(index);
            }
        }
    }

    void validateAndAccept()
    {
        const AdminUserDraft value = draft();
        const QString error = AdminRules::validateDraft(
            value, !m_editMode, generatePassword(), manualPassword());
        if (!error.isEmpty()) {
            showError(error);
            return;
        }
        if (m_editMode && value.toPatch(m_current).isEmpty()) {
            showError(QStringLiteral("Изменений нет."));
            return;
        }
        accept();
    }

    QVector<AdminUser> m_users;
    AdminUser m_current;
    bool m_editMode = false;

    QLabel *m_intro = nullptr;
    QLineEdit *m_fullName = nullptr;
    QLineEdit *m_username = nullptr;
    QLineEdit *m_position = nullptr;
    QLineEdit *m_workplace = nullptr;
    QLineEdit *m_department = nullptr;
    QComboBox *m_role = nullptr;
    QComboBox *m_manager = nullptr;
    QLineEdit *m_email = nullptr;
    QLineEdit *m_phone = nullptr;
    QLabel *m_status = nullptr;
    QGroupBox *m_passwordBox = nullptr;
    QCheckBox *m_generateOnServer = nullptr;
    QLineEdit *m_password = nullptr;
    QPushButton *m_generateLocal = nullptr;
    QLineEdit *m_rdpHost = nullptr;
    QSpinBox *m_rdpPort = nullptr;
    QCheckBox *m_rdpEnabled = nullptr;
    QLabel *m_error = nullptr;
    QDialogButtonBox *m_buttons = nullptr;
};

class AdminSessionsDialog : public QDialog
{
public:
    AdminSessionsDialog(ApiClient *api, const AdminUser &user,
                        QWidget *parent)
        : QDialog(parent)
        , m_api(api)
        , m_user(user)
    {
        setWindowTitle(QStringLiteral("Сессии: %1").arg(user.displayName()));
        setModal(true);
        resize(820, 460);

        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(14, 12, 14, 12);
        layout->setSpacing(8);

        auto *intro = new QLabel(
            QStringLiteral(
                "История сессий и устройств. Отзыв закрывает refresh-токен "
                "и WebSocket-сессию; пароль не меняется. Пароли и токены "
                "здесь не показываются."),
            this);
        intro->setWordWrap(true);
        layout->addWidget(intro);

        m_table = new QTableWidget(this);
        m_table->setObjectName(QStringLiteral("adminSessionsTable"));
        m_table->setColumnCount(7);
        m_table->setHorizontalHeaderLabels({
            QStringLiteral("Устройство"),
            QStringLiteral("Платформа"),
            QStringLiteral("IP"),
            QStringLiteral("Создана"),
            QStringLiteral("Активность"),
            QStringLiteral("Истекает"),
            QStringLiteral("Статус"),
        });
        m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
        m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
        m_table->setSelectionMode(QAbstractItemView::SingleSelection);
        m_table->setAlternatingRowColors(true);
        m_table->verticalHeader()->setVisible(false);
        m_table->horizontalHeader()->setSectionResizeMode(
            QHeaderView::ResizeToContents);
        m_table->horizontalHeader()->setSectionResizeMode(
            0, QHeaderView::Stretch);
        layout->addWidget(m_table, 1);

        m_status = new QLabel(QStringLiteral("Загрузка сессий…"), this);
        m_status->setStyleSheet(QStringLiteral("color: palette(text);"));
        layout->addWidget(m_status);
        m_error = new QLabel(this);
        m_error->setWordWrap(true);
        m_error->setStyleSheet(QStringLiteral("color: #EF5350;"));
        m_error->hide();
        layout->addWidget(m_error);

        auto *buttons = new QHBoxLayout;
        m_revoke = new QPushButton(
            QStringLiteral("Отозвать выбранную"), this);
        m_revoke->setObjectName(
            QStringLiteral("adminRevokeSessionButton"));
        m_revoke->setEnabled(false);
        auto *close = new QPushButton(QStringLiteral("Закрыть"), this);
        buttons->addWidget(m_revoke);
        buttons->addStretch(1);
        buttons->addWidget(close);
        layout->addLayout(buttons);

        connect(close, &QPushButton::clicked, this, &QDialog::accept);
        connect(m_table, &QTableWidget::itemSelectionChanged, this,
                [this]() { updateActions(); });
        connect(m_revoke, &QPushButton::clicked, this, [this]() {
            const QString sessionId = selectedSessionId();
            if (sessionId.isEmpty()) {
                return;
            }
            if (!confirmAction(
                    this, QStringLiteral("Отзыв сессии"),
                    QStringLiteral(
                        "Отозвать выбранную сессию? Устройству придётся "
                        "войти заново. Текущую сессию администратора "
                        "отозвать нельзя."),
                    QStringLiteral("Отозвать"))) {
                return;
            }
            m_error->hide();
            m_revoke->setEnabled(false);
            m_api->adminRevokeUserSession(m_user.id, sessionId);
        });

        connect(m_api, &ApiClient::adminSessionsReceived, this,
                [this](const QString &userId,
                       const QVector<AdminSession> &sessions) {
                    if (userId != m_user.id) {
                        return;
                    }
                    m_sessions = sessions;
                    populate();
                    m_error->hide();
                    m_status->setText(
                        QStringLiteral("Сессий: %1").arg(sessions.size()));
                });
        connect(m_api, &ApiClient::adminSessionRevoked, this,
                [this](const QString &userId, const QString &) {
                    if (userId != m_user.id) {
                        return;
                    }
                    m_status->setText(QStringLiteral("Сессия отозвана."));
                    m_api->adminListUserSessions(m_user.id);
                });
        connect(m_api, &ApiClient::requestFailedDetailed, this,
                [this](const QString &operation, const QString &message,
                       const QString &, int) {
                    if (operation != QStringLiteral("adminListUserSessions")
                        && operation
                            != QStringLiteral("adminRevokeUserSession")) {
                        return;
                    }
                    m_error->setText(message);
                    m_error->show();
                    m_status->setText(QStringLiteral("Ошибка."));
                    updateActions();
                });

        m_api->adminListUserSessions(m_user.id);
    }

private:
    QString selectedSessionId() const
    {
        if (!m_table || m_table->currentRow() < 0) {
            return QString();
        }
        const QTableWidgetItem *item =
            m_table->item(m_table->currentRow(), 0);
        return item ? item->data(Qt::UserRole).toString() : QString();
    }

    AdminSession selectedSession() const
    {
        const QString id = selectedSessionId();
        for (const AdminSession &session : m_sessions) {
            if (session.id == id) {
                return session;
            }
        }
        return AdminSession();
    }

    void updateActions()
    {
        const AdminSession session = selectedSession();
        m_revoke->setEnabled(session.isValid() && !session.isRevoked()
                             && !session.current);
        if (session.current) {
            m_revoke->setToolTip(
                QStringLiteral("Текущую сессию администратора нельзя "
                               "отозвать из этого диалога."));
        } else {
            m_revoke->setToolTip(QString());
        }
    }

    void populate()
    {
        const QString selected = selectedSessionId();
        m_table->setRowCount(0);
        m_table->setRowCount(m_sessions.size());
        for (int row = 0; row < m_sessions.size(); ++row) {
            const AdminSession &session = m_sessions.at(row);
            const QStringList values{
                dashIfEmpty(session.deviceName),
                dashIfEmpty(session.platform),
                dashIfEmpty(session.ipAddress),
                AdminRules::formatDateTime(session.createdAtMs),
                AdminRules::formatDateTime(session.lastSeenAtMs),
                AdminRules::formatDateTime(session.expiresAtMs),
                session.statusLabel(),
            };
            for (int column = 0; column < values.size(); ++column) {
                auto *item = new QTableWidgetItem(values.at(column));
                if (column == 0) {
                    item->setData(Qt::UserRole, session.id);
                }
                if (column == 6 && session.isRevoked()) {
                    item->setForeground(QColor(0xB3261E));
                }
                m_table->setItem(row, column, item);
            }
            if (session.id == selected) {
                m_table->selectRow(row);
            }
        }
        updateActions();
    }

    ApiClient *m_api = nullptr;
    AdminUser m_user;
    QVector<AdminSession> m_sessions;
    QTableWidget *m_table = nullptr;
    QLabel *m_status = nullptr;
    QLabel *m_error = nullptr;
    QPushButton *m_revoke = nullptr;
};

} // namespace

AdminPage::AdminPage(ApiClient *api, QWidget *parent)
    : QWidget(parent)
    , m_api(api)
{
    Q_ASSERT(m_api);

    m_userSearchTimer = new QTimer(this);
    m_userSearchTimer->setSingleShot(true);
    m_userSearchTimer->setInterval(350);
    connect(m_userSearchTimer, &QTimer::timeout, this,
            [this]() { requestUsers(false); });

    setupUi();

    connect(m_api, &ApiClient::adminUsersReceived, this,
            &AdminPage::handleUsersReceived);
    connect(m_api, &ApiClient::adminUserCreated, this,
            [this](const AdminUser &user, const QString &temporaryPassword,
                   bool mustChangePassword, const QString &) {
                setBusy(false);
                upsertUser(user);
                m_usersError->hide();
                if (!temporaryPassword.isEmpty()) {
                    showOneTimePassword(
                        temporaryPassword,
                        QStringLiteral("Временный пароль создан"));
                }
                statusMessage(
                    mustChangePassword
                        ? QStringLiteral("Сотрудник %1 создан. При первом "
                                         "входе потребуется смена пароля.")
                              .arg(user.displayName())
                        : QStringLiteral("Сотрудник %1 создан.")
                              .arg(user.displayName()),
                    8000);
                requestUsers(false);
            });
    connect(m_api, &ApiClient::adminUserUpdated, this,
            [this](const AdminUser &user) {
                setBusy(false);
                upsertUser(user);
                m_usersError->hide();
                statusMessage(QStringLiteral("Карточка %1 сохранена.")
                                  .arg(user.displayName()),
                              6000);
            });
    connect(m_api, &ApiClient::adminUserDisabled, this,
            [this](const AdminUser &user) {
                setBusy(false);
                upsertUser(user);
                m_usersError->hide();
                statusMessage(QStringLiteral("Пользователь %1 отключён, "
                                             "его сессии отозваны.")
                                  .arg(user.displayName()),
                              8000);
            });
    connect(m_api, &ApiClient::adminUserEnabled, this,
            [this](const AdminUser &user) {
                setBusy(false);
                upsertUser(user);
                m_usersError->hide();
                statusMessage(QStringLiteral("Пользователь %1 включён.")
                                  .arg(user.displayName()),
                              6000);
            });
    connect(m_api, &ApiClient::adminUserDeleted, this,
            [this](const QString &userId) {
                setBusy(false);
                for (int index = m_users.size() - 1; index >= 0; --index) {
                    if (m_users.at(index).id == userId) {
                        m_users.removeAt(index);
                    }
                }
                m_usersById.remove(userId);
                populateUsers();
                m_usersError->hide();
                statusMessage(QStringLiteral("Пользователь удалён. "
                                             "История сохранена."),
                              7000);
            });
    connect(m_api, &ApiClient::adminPasswordReset, this,
            [this](const QString &userId, const QString &temporaryPassword,
                   bool) {
                setBusy(false);
                const AdminUser user = m_usersById.value(userId);
                if (!temporaryPassword.isEmpty()) {
                    showOneTimePassword(
                        temporaryPassword,
                        QStringLiteral("Пароль сброшен"));
                } else {
                    QMessageBox::information(
                        this, QStringLiteral("Пароль сброшен"),
                        QStringLiteral("Сервер не вернул временный пароль. "
                                       "Сбросьте пароль ещё раз или задайте "
                                       "его вручную."));
                }
                statusMessage(
                    user.isValid()
                        ? QStringLiteral("Пароль %1 сброшен; все сессии "
                                         "отозваны.")
                              .arg(user.displayName())
                        : QStringLiteral("Пароль сброшен; все сессии "
                                         "отозваны."),
                    8000);
            });
    connect(m_api, &ApiClient::adminSessionsRevoked, this,
            [this](const QString &userId, int count) {
                setBusy(false);
                const AdminUser user = m_usersById.value(userId);
                statusMessage(
                    count >= 0
                        ? QStringLiteral("Сессии %1 отозваны (%2).")
                              .arg(user.isValid()
                                       ? user.displayName()
                                       : QStringLiteral("пользователя"),
                                   QString::number(count))
                        : QStringLiteral("Сессии %1 отозваны.")
                              .arg(user.isValid()
                                       ? user.displayName()
                                       : QStringLiteral("пользователя")),
                    6000);
            });
    connect(m_api, &ApiClient::adminStorageSettingsReceived, this,
            &AdminPage::applyStorageSettings);
    connect(m_api, &ApiClient::adminStorageSettingsUpdated, this,
            [this](const StorageSettings &settings) {
                setBusy(false);
                applyStorageSettings(settings);
                m_storageError->hide();
                statusMessage(QStringLiteral("Настройки хранилища сохранены."),
                              6000);
                requestStorage();
            });
    connect(m_api, &ApiClient::adminStorageUsageReceived, this,
            &AdminPage::applyStorageUsage);
    connect(m_api, &ApiClient::adminCleanupStarted, this,
            [this](const CleanupRun &run) {
                setBusy(false);
                m_storageError->hide();
                QString text = QStringLiteral(
                    "Очистка: %1 | освобождено %2 | удалено файлов: %3 | "
                    "вложений: %4 | пропущено защищённых: %5")
                    .arg(AdminRules::cleanupStatusLabel(run.status),
                         formatByteSize(run.freedBytes),
                         QString::number(run.deletedBlobs),
                         QString::number(run.deletedAttachments),
                         formatByteSize(run.skippedProtectedBytes));
                if (!run.error.isEmpty()) {
                    text += QStringLiteral(" | ошибка: ") + run.error;
                }
                m_storageRun->setText(text);
                m_storageRun->setWordWrap(true);
                m_storageRun->setStyleSheet(
                    run.error.isEmpty()
                        ? QStringLiteral("color: palette(text);")
                        : QStringLiteral("color: #EF5350;"));
                if (run.status == QStringLiteral("running")) {
                    QTimer::singleShot(2000, this, [this]() {
                        if (m_admin) {
                            requestStorage();
                        }
                    });
                } else {
                    requestStorage();
                }
            });
    connect(m_api, &ApiClient::adminAuditReceived, this,
            [this](const QVector<AuditEntry> &entries, bool hasMore,
                   const QString &nextCursor, int nextOffset) {
                m_auditLoading = false;
                m_auditMoreButton->setEnabled(hasMore);
                m_auditMoreButton->setVisible(hasMore);
                appendAuditEntries(entries, m_auditAppendRequest);
                m_auditAppendRequest = false;
                m_auditNextCursor = nextCursor;
                m_auditNextOffset = nextOffset;
                m_auditHasMore = hasMore;
                populateAudit();
                m_auditError->hide();
                m_auditStatus->setText(
                    QStringLiteral("Загружено записей: %1%2")
                        .arg(m_auditEntries.size())
                        .arg(hasMore
                                 ? QStringLiteral(" (есть ещё)")
                                 : QString()));
            });
    connect(m_api, &ApiClient::adminStatusReceived, this,
            &AdminPage::applyServerStatus);
    connect(m_api, &ApiClient::requestFailedDetailed, this,
            &AdminPage::handleRequestFailed);
    connect(m_api, &ApiClient::supportInfoReceived, this,
            [this](const QString &userId, const QJsonObject &info) {
                if (m_rdpRequestUserId.isEmpty()
                    || m_rdpRequestUserId != userId) {
                    return;
                }
                m_rdpRequestUserId.clear();
                const bool enabled =
                    info.value(QStringLiteral("rdp_enabled")).toBool();
                const bool available =
                    info.value(QStringLiteral("available")).toBool();
                const QString host =
                    info.value(QStringLiteral("rdp_host")).toString();
                const int port =
                    info.value(QStringLiteral("rdp_port")).toInt(3389);
                QString text = QStringLiteral(
                    "Пользователь: %1\nRDP разрешён: %2\n"
                    "Доступен: %3\nХост: %4:%5\nКомпьютер: %6\n"
                    "Последний IP: %7")
                    .arg(dashIfEmpty(
                             info.value(QStringLiteral("full_name")).toString()),
                         enabled ? QStringLiteral("да")
                                 : QStringLiteral("нет"),
                         available ? QStringLiteral("да")
                                   : QStringLiteral("нет"),
                         dashIfEmpty(host), QString::number(port),
                         dashIfEmpty(info.value(QStringLiteral("hostname"))
                                         .toString()),
                         dashIfEmpty(info.value(QStringLiteral("last_ip"))
                                         .toString()));
                const QString instructions =
                    info.value(QStringLiteral("instructions")).toString();
                if (!instructions.trimmed().isEmpty()) {
                    text += QStringLiteral("\n\n") + instructions;
                }
                if (!enabled) {
                    text += QStringLiteral(
                        "\n\nRDP не разрешён пользователем (opt-in). "
                        "Включить его за сотрудника нельзя.");
                }
                QMessageBox::information(this, QStringLiteral("RDP"),
                                         text);
            });
}

void AdminPage::setupUi()
{
    setObjectName(QStringLiteral("adminPage"));

    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(14, 12, 14, 10);
    root->setSpacing(8);

    auto *header = new QHBoxLayout;
    auto *back = new QPushButton(QStringLiteral("← К чатам"), this);
    back->setObjectName(QStringLiteral("adminBackButton"));
    back->setToolTip(QStringLiteral("Вернуться к списку чатов"));
    connect(back, &QPushButton::clicked, this, &AdminPage::backRequested);
    header->addWidget(back);
    auto *heading = new QLabel(QStringLiteral("Администрирование"), this);
    heading->setStyleSheet(
        QStringLiteral("font-size: 18px; font-weight: 600;"));
    header->addWidget(heading);
    header->addStretch(1);
    auto *onlyAdmin = new QLabel(
        QStringLiteral("Только для роли admin"), this);
    onlyAdmin->setStyleSheet(QStringLiteral("color: palette(text);"));
    header->addWidget(onlyAdmin);
    root->addLayout(header);

    m_accessLabel = new QLabel(
        QStringLiteral("Раздел доступен только администратору."), this);
    m_accessLabel->setWordWrap(true);
    m_accessLabel->setStyleSheet(QStringLiteral("color: #EF5350;"));
    m_accessLabel->hide();
    root->addWidget(m_accessLabel);

    m_tabs = new QTabWidget(this);
    m_tabs->setObjectName(QStringLiteral("adminTabs"));
    m_tabs->addTab(createUsersTab(), QStringLiteral("Пользователи"));
    m_tabs->addTab(createStorageTab(), QStringLiteral("Хранилище"));
    m_tabs->addTab(createAuditTab(), QStringLiteral("Аудит/Статус"));
    connect(m_tabs, &QTabWidget::currentChanged, this, [this](int) {
        if (m_admin && isVisible()) {
            refreshCurrentTab();
        }
    });
    root->addWidget(m_tabs, 1);

    m_tabs->setEnabled(false);
    updateUserActions();
}

QWidget *AdminPage::createUsersTab()
{
    auto *tab = new QWidget(this);
    auto *layout = new QVBoxLayout(tab);
    layout->setContentsMargins(8, 10, 8, 8);
    layout->setSpacing(8);

    auto *filters = new QHBoxLayout;
    filters->setSpacing(8);
    m_userSearch = new QLineEdit(tab);
    m_userSearch->setObjectName(QStringLiteral("adminUserSearch"));
    m_userSearch->setPlaceholderText(
        QStringLiteral("Поиск: ФИО, логин, должность"));
    m_userSearch->setClearButtonEnabled(true);
    filters->addWidget(m_userSearch, 1);

    m_userStatusFilter = new QComboBox(tab);
    m_userStatusFilter->setObjectName(
        QStringLiteral("adminUserStatusFilter"));
    m_userStatusFilter->addItem(QStringLiteral("Все статусы"), QString());
    m_userStatusFilter->addItem(QStringLiteral("Активные"),
                                QStringLiteral("active"));
    m_userStatusFilter->addItem(QStringLiteral("Отключённые"),
                                QStringLiteral("disabled"));
    filters->addWidget(m_userStatusFilter);

    m_userRoleFilter = new QComboBox(tab);
    m_userRoleFilter->setObjectName(QStringLiteral("adminUserRoleFilter"));
    m_userRoleFilter->addItem(QStringLiteral("Все роли"), QString());
    m_userRoleFilter->addItem(QStringLiteral("Администраторы"),
                              QStringLiteral("admin"));
    m_userRoleFilter->addItem(QStringLiteral("Руководители"),
                              QStringLiteral("manager"));
    m_userRoleFilter->addItem(QStringLiteral("Сотрудники"),
                              QStringLiteral("employee"));
    filters->addWidget(m_userRoleFilter);

    m_usersRefreshButton =
        new QPushButton(QStringLiteral("Обновить"), tab);
    m_usersRefreshButton->setObjectName(
        QStringLiteral("adminUsersRefresh"));
    filters->addWidget(m_usersRefreshButton);
    m_createUserButton =
        new QPushButton(QStringLiteral("Создать пользователя…"), tab);
    m_createUserButton->setObjectName(
        QStringLiteral("adminCreateUserButton"));
    filters->addWidget(m_createUserButton);
    layout->addLayout(filters);

    m_usersTable = new QTableWidget(tab);
    m_usersTable->setObjectName(QStringLiteral("adminUsersTable"));
    m_usersTable->setColumnCount(9);
    m_usersTable->setHorizontalHeaderLabels({
        QStringLiteral("ФИО"),
        QStringLiteral("Логин"),
        QStringLiteral("Роль"),
        QStringLiteral("Статус"),
        QStringLiteral("Должность"),
        QStringLiteral("Место работы"),
        QStringLiteral("Подразделение"),
        QStringLiteral("Контакты"),
        QStringLiteral("Последняя активность"),
    });
    m_usersTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_usersTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_usersTable->setSelectionMode(QAbstractItemView::SingleSelection);
    m_usersTable->setAlternatingRowColors(true);
    m_usersTable->verticalHeader()->setVisible(false);
    m_usersTable->horizontalHeader()->setStretchLastSection(false);
    m_usersTable->horizontalHeader()->setSectionResizeMode(
        QHeaderView::ResizeToContents);
    m_usersTable->horizontalHeader()->setSectionResizeMode(
        0, QHeaderView::Stretch);
    m_usersTable->horizontalHeader()->setSectionResizeMode(
        4, QHeaderView::ResizeToContents);
    layout->addWidget(m_usersTable, 1);

    m_userSelection = new QLabel(
        QStringLiteral("Пользователь не выбран."), tab);
    m_userSelection->setWordWrap(true);
    layout->addWidget(m_userSelection);

    auto *actions = new QHBoxLayout;
    actions->setSpacing(6);
    m_editUserButton = new QPushButton(QStringLiteral("Изменить…"), tab);
    m_editUserButton->setObjectName(QStringLiteral("adminEditUserButton"));
    actions->addWidget(m_editUserButton);
    m_toggleUserButton =
        new QPushButton(QStringLiteral("Отключить"), tab);
    m_toggleUserButton->setObjectName(
        QStringLiteral("adminToggleUserButton"));
    actions->addWidget(m_toggleUserButton);
    m_deleteUserButton =
        new QPushButton(QStringLiteral("Удалить…"), tab);
    m_deleteUserButton->setObjectName(
        QStringLiteral("adminDeleteUserButton"));
    actions->addWidget(m_deleteUserButton);
    m_resetPasswordButton =
        new QPushButton(QStringLiteral("Сбросить пароль…"), tab);
    m_resetPasswordButton->setObjectName(
        QStringLiteral("adminResetPasswordButton"));
    actions->addWidget(m_resetPasswordButton);
    m_revokeSessionsButton =
        new QPushButton(QStringLiteral("Отозвать сессии…"), tab);
    m_revokeSessionsButton->setObjectName(
        QStringLiteral("adminRevokeSessionsButton"));
    actions->addWidget(m_revokeSessionsButton);
    m_sessionsButton = new QPushButton(QStringLiteral("Сессии…"), tab);
    m_sessionsButton->setObjectName(
        QStringLiteral("adminUserSessionsButton"));
    actions->addWidget(m_sessionsButton);
    m_rdpInfoButton =
        new QPushButton(QStringLiteral("RDP-информация"), tab);
    m_rdpInfoButton->setObjectName(QStringLiteral("adminRdpInfoButton"));
    actions->addWidget(m_rdpInfoButton);
    actions->addStretch(1);
    layout->addLayout(actions);

    m_usersStatus = new QLabel(tab);
    m_usersStatus->setStyleSheet(QStringLiteral("color: palette(text);"));
    layout->addWidget(m_usersStatus);

    m_usersError = new QLabel(tab);
    m_usersError->setWordWrap(true);
    m_usersError->setStyleSheet(QStringLiteral("color: #EF5350;"));
    m_usersError->hide();
    layout->addWidget(m_usersError);

    m_usersMoreButton =
        new QPushButton(QStringLiteral("Загрузить ещё"), tab);
    m_usersMoreButton->setObjectName(QStringLiteral("adminUsersMore"));
    m_usersMoreButton->hide();
    layout->addWidget(m_usersMoreButton, 0, Qt::AlignLeft);

    connect(m_userSearch, &QLineEdit::textChanged, this, [this]() {
        m_userSearchTimer->start();
    });
    connect(m_userSearch, &QLineEdit::returnPressed, this, [this]() {
        m_userSearchTimer->stop();
        requestUsers(false);
    });
    connect(m_userStatusFilter, &QComboBox::currentIndexChanged, this,
            [this](int) { requestUsers(false); });
    connect(m_userRoleFilter, &QComboBox::currentIndexChanged, this,
            [this](int) { requestUsers(false); });
    connect(m_usersRefreshButton, &QPushButton::clicked, this,
            [this]() { requestUsers(false); });
    connect(m_createUserButton, &QPushButton::clicked, this,
            &AdminPage::createUser);
    connect(m_editUserButton, &QPushButton::clicked, this,
            &AdminPage::editSelectedUser);
    connect(m_toggleUserButton, &QPushButton::clicked, this,
            &AdminPage::toggleSelectedUser);
    connect(m_deleteUserButton, &QPushButton::clicked, this,
            &AdminPage::deleteSelectedUser);
    connect(m_resetPasswordButton, &QPushButton::clicked, this,
            &AdminPage::resetSelectedPassword);
    connect(m_revokeSessionsButton, &QPushButton::clicked, this,
            &AdminPage::revokeSelectedSessions);
    connect(m_sessionsButton, &QPushButton::clicked, this,
            &AdminPage::showSelectedSessions);
    connect(m_rdpInfoButton, &QPushButton::clicked, this,
            &AdminPage::showSelectedRdpInfo);
    connect(m_usersMoreButton, &QPushButton::clicked, this,
            [this]() { requestUsers(true); });
    connect(m_usersTable, &QTableWidget::itemSelectionChanged, this,
            &AdminPage::updateUserActions);
    connect(m_usersTable, &QTableWidget::cellDoubleClicked, this,
            [this](int, int) { editSelectedUser(); });

    return tab;
}

QWidget *AdminPage::createStorageTab()
{
    auto *tab = new QWidget(this);
    auto *outer = new QVBoxLayout(tab);
    outer->setContentsMargins(8, 10, 8, 8);
    outer->setSpacing(8);

    auto *scroll = new QScrollArea(tab);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    auto *content = new QWidget(scroll);
    auto *layout = new QVBoxLayout(content);
    layout->setContentsMargins(2, 2, 2, 2);
    layout->setSpacing(10);

    auto *quotaBox = new QGroupBox(
        QStringLiteral("Квота и очистка"), content);
    auto *quotaGrid = new QGridLayout(quotaBox);
    quotaGrid->setColumnStretch(2, 1);

    auto addSpinRow = [&](int row, const QString &label, const QString &name,
                          QDoubleSpinBox **spin, QLabel **bytes) {
        quotaGrid->addWidget(new QLabel(label, quotaBox), row, 0);
        auto *editor = new QDoubleSpinBox(quotaBox);
        editor->setObjectName(name);
        editor->setDecimals(3);
        editor->setRange(0.001, 10240.0);
        editor->setSuffix(QStringLiteral(" ГБ"));
        editor->setSingleStep(0.5);
        quotaGrid->addWidget(editor, row, 1);
        auto *bytesLabel = new QLabel(QStringLiteral("0 Б"), quotaBox);
        bytesLabel->setStyleSheet(QStringLiteral("color: palette(text);"));
        quotaGrid->addWidget(bytesLabel, row, 2);
        *spin = editor;
        *bytes = bytesLabel;
    };

    addSpinRow(0, QStringLiteral("Базовая квота Q:"),
               QStringLiteral("adminStorageQuota"), &m_quotaSpin,
               &m_quotaBytesLabel);
    addSpinRow(1, QStringLiteral("Дневная надбавка E:"),
               QStringLiteral("adminStorageExtra"), &m_extraSpin,
               &m_extraBytesLabel);
    addSpinRow(2, QStringLiteral("Очищаемый объём C:"),
               QStringLiteral("adminStorageCleanup"), &m_cleanupSpin,
               &m_cleanupBytesLabel);
    m_extraSpin->setRange(0.0, 10.0);

    m_storageQuotaLabel = new QLabel(quotaBox);
    m_storageQuotaLabel->setWordWrap(true);
    quotaGrid->addWidget(m_storageQuotaLabel, 3, 0, 1, 3);

    m_storageWarning = new QLabel(quotaBox);
    m_storageWarning->setObjectName(
        QStringLiteral("adminStorageWarning"));
    m_storageWarning->setWordWrap(true);
    quotaGrid->addWidget(m_storageWarning, 4, 0, 1, 3);

    m_storageBlocked = new QLabel(quotaBox);
    m_storageBlocked->setObjectName(
        QStringLiteral("adminStorageBlocked"));
    m_storageBlocked->setWordWrap(true);
    quotaGrid->addWidget(m_storageBlocked, 5, 0, 1, 3);

    quotaGrid->addWidget(mutedLabel(
        QStringLiteral("1 ГБ = 1024³ байт. Сервер дополнительно проверяет "
                       "Q + E ≤ 80%% тома; C не может превышать Q."),
        quotaBox), 6, 0, 1, 3);
    layout->addWidget(quotaBox);

    auto *usageBox = new QGroupBox(
        QStringLiteral("Использование"), content);
    auto *usageLayout = new QVBoxLayout(usageBox);
    m_storageUsageLabel = new QLabel(usageBox);
    m_storageUsageLabel->setWordWrap(true);
    usageLayout->addWidget(m_storageUsageLabel);
    m_storageDiskLabel = new QLabel(usageBox);
    m_storageDiskLabel->setWordWrap(true);
    usageLayout->addWidget(m_storageDiskLabel);
    layout->addWidget(usageBox);

    auto *cleanupBox = new QGroupBox(
        QStringLiteral("Автоочистка"), content);
    auto *cleanupLayout = new QVBoxLayout(cleanupBox);
    m_storageCleanupLabel = new QLabel(cleanupBox);
    m_storageCleanupLabel->setWordWrap(true);
    cleanupLayout->addWidget(m_storageCleanupLabel);
    m_storageRun = new QLabel(cleanupBox);
    m_storageRun->setObjectName(QStringLiteral("adminStorageRun"));
    m_storageRun->setWordWrap(true);
    cleanupLayout->addWidget(m_storageRun);
    auto *cleanupRow = new QHBoxLayout;
    m_cleanupButton =
        new QPushButton(QStringLiteral("Очистить сейчас…"), cleanupBox);
    m_cleanupButton->setObjectName(
        QStringLiteral("adminStorageCleanupButton"));
    m_cleanupButton->setToolTip(
        QStringLiteral("Запустить тот же алгоритм, что в 00:00. "
                       "Защищённые файлы активных заданий не удаляются."));
    cleanupRow->addWidget(m_cleanupButton);
    cleanupRow->addStretch(1);
    m_storageRefreshButton =
        new QPushButton(QStringLiteral("Обновить"), cleanupBox);
    m_storageRefreshButton->setObjectName(
        QStringLiteral("adminStorageRefresh"));
    cleanupRow->addWidget(m_storageRefreshButton);
    m_storageSaveButton =
        new QPushButton(QStringLiteral("Сохранить настройки"), cleanupBox);
    m_storageSaveButton->setObjectName(
        QStringLiteral("adminStorageSave"));
    cleanupRow->addWidget(m_storageSaveButton);
    cleanupLayout->addLayout(cleanupRow);
    layout->addWidget(cleanupBox);

    m_storageError = new QLabel(content);
    m_storageError->setWordWrap(true);
    m_storageError->setStyleSheet(QStringLiteral("color: #EF5350;"));
    m_storageError->hide();
    layout->addWidget(m_storageError);
    layout->addStretch(1);

    scroll->setWidget(content);
    outer->addWidget(scroll, 1);

    connect(m_quotaSpin, &QDoubleSpinBox::valueChanged, this,
            [this](double) { updateStorageSummary(); });
    connect(m_extraSpin, &QDoubleSpinBox::valueChanged, this,
            [this](double) { updateStorageSummary(); });
    connect(m_cleanupSpin, &QDoubleSpinBox::valueChanged, this,
            [this](double) { updateStorageSummary(); });
    connect(m_storageRefreshButton, &QPushButton::clicked, this,
            &AdminPage::requestStorage);
    connect(m_storageSaveButton, &QPushButton::clicked, this,
            &AdminPage::saveStorageSettings);
    connect(m_cleanupButton, &QPushButton::clicked, this,
            &AdminPage::runCleanup);

    updateStorageSummary();
    return tab;
}

QWidget *AdminPage::createAuditTab()
{
    auto *tab = new QWidget(this);
    auto *layout = new QVBoxLayout(tab);
    layout->setContentsMargins(8, 10, 8, 8);
    layout->setSpacing(8);

    auto *inner = new QTabWidget(tab);
    inner->setObjectName(QStringLiteral("adminAuditTabs"));

    auto *audit = new QWidget(inner);
    auto *auditLayout = new QVBoxLayout(audit);
    auditLayout->setContentsMargins(6, 8, 6, 6);
    auditLayout->setSpacing(6);

    auto *firstRow = new QHBoxLayout;
    firstRow->setSpacing(8);
    m_auditAction = new QLineEdit(audit);
    m_auditAction->setObjectName(QStringLiteral("adminAuditAction"));
    m_auditAction->setPlaceholderText(
        QStringLiteral("Действие, например admin.user_created"));
    m_auditAction->setClearButtonEnabled(true);
    firstRow->addWidget(m_auditAction, 1);
    m_auditActor = new QLineEdit(audit);
    m_auditActor->setObjectName(QStringLiteral("adminAuditActor"));
    m_auditActor->setPlaceholderText(
        QStringLiteral("ID актора (UUID)"));
    firstRow->addWidget(m_auditActor, 1);
    m_auditTarget = new QLineEdit(audit);
    m_auditTarget->setObjectName(QStringLiteral("adminAuditTarget"));
    m_auditTarget->setPlaceholderText(
        QStringLiteral("ID цели (UUID)"));
    firstRow->addWidget(m_auditTarget, 1);
    auditLayout->addLayout(firstRow);

    auto *secondRow = new QHBoxLayout;
    secondRow->setSpacing(8);
    m_auditPeriodCheck = new QCheckBox(
        QStringLiteral("За период"), audit);
    m_auditPeriodCheck->setObjectName(
        QStringLiteral("adminAuditPeriodCheck"));
    secondRow->addWidget(m_auditPeriodCheck);

    m_auditFrom = new QDateTimeEdit(
        QDateTime::currentDateTime().addDays(-7), audit);
    m_auditFrom->setObjectName(QStringLiteral("adminAuditFrom"));
    m_auditFrom->setCalendarPopup(true);
    m_auditFrom->setDisplayFormat(QStringLiteral("dd.MM.yyyy HH:mm"));
    m_auditFrom->setEnabled(false);
    secondRow->addWidget(m_auditFrom);

    secondRow->addWidget(new QLabel(QStringLiteral("—"), audit));
    m_auditTo = new QDateTimeEdit(QDateTime::currentDateTime(), audit);
    m_auditTo->setObjectName(QStringLiteral("adminAuditTo"));
    m_auditTo->setCalendarPopup(true);
    m_auditTo->setDisplayFormat(QStringLiteral("dd.MM.yyyy HH:mm"));
    m_auditTo->setEnabled(false);
    secondRow->addWidget(m_auditTo);

    secondRow->addWidget(new QLabel(QStringLiteral("Записей:"), audit));
    m_auditLimit = new QSpinBox(audit);
    m_auditLimit->setObjectName(QStringLiteral("adminAuditLimit"));
    m_auditLimit->setRange(1, 200);
    m_auditLimit->setValue(50);
    secondRow->addWidget(m_auditLimit);
    secondRow->addStretch(1);

    m_auditRefreshButton =
        new QPushButton(QStringLiteral("Применить"), audit);
    m_auditRefreshButton->setObjectName(
        QStringLiteral("adminAuditRefresh"));
    secondRow->addWidget(m_auditRefreshButton);
    auditLayout->addLayout(secondRow);

    m_auditTable = new QTableWidget(audit);
    m_auditTable->setObjectName(QStringLiteral("adminAuditTable"));
    m_auditTable->setColumnCount(6);
    m_auditTable->setHorizontalHeaderLabels({
        QStringLiteral("Время"),
        QStringLiteral("Актор"),
        QStringLiteral("Действие"),
        QStringLiteral("Цель"),
        QStringLiteral("IP"),
        QStringLiteral("Детали"),
    });
    m_auditTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_auditTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_auditTable->setSelectionMode(QAbstractItemView::SingleSelection);
    m_auditTable->setAlternatingRowColors(true);
    m_auditTable->verticalHeader()->setVisible(false);
    m_auditTable->horizontalHeader()->setSectionResizeMode(
        QHeaderView::ResizeToContents);
    m_auditTable->horizontalHeader()->setSectionResizeMode(
        5, QHeaderView::Stretch);
    auditLayout->addWidget(m_auditTable, 1);

    m_auditStatus = new QLabel(audit);
    m_auditStatus->setStyleSheet(QStringLiteral("color: palette(text);"));
    auditLayout->addWidget(m_auditStatus);
    m_auditError = new QLabel(audit);
    m_auditError->setWordWrap(true);
    m_auditError->setStyleSheet(QStringLiteral("color: #EF5350;"));
    m_auditError->hide();
    auditLayout->addWidget(m_auditError);
    m_auditMoreButton =
        new QPushButton(QStringLiteral("Загрузить ещё"), audit);
    m_auditMoreButton->setObjectName(QStringLiteral("adminAuditMore"));
    m_auditMoreButton->hide();
    auditLayout->addWidget(m_auditMoreButton, 0, Qt::AlignLeft);

    connect(m_auditPeriodCheck, &QCheckBox::toggled, this,
            [this](bool enabled) {
                m_auditFrom->setEnabled(enabled);
                m_auditTo->setEnabled(enabled);
            });
    connect(m_auditRefreshButton, &QPushButton::clicked, this,
            [this]() { requestAudit(false); });
    connect(m_auditAction, &QLineEdit::returnPressed, this,
            [this]() { requestAudit(false); });
    connect(m_auditMoreButton, &QPushButton::clicked, this,
            [this]() { requestAudit(true); });

    inner->addTab(audit, QStringLiteral("Аудит"));
    inner->addTab(createStatusPanel(), QStringLiteral("Статус"));
    layout->addWidget(inner, 1);
    return tab;
}

QWidget *AdminPage::createStatusPanel()
{
    auto *panel = new QWidget(this);
    auto *layout = new QVBoxLayout(panel);
    layout->setContentsMargins(10, 10, 10, 10);
    layout->setSpacing(8);

    auto *header = new QHBoxLayout;
    auto *title = new QLabel(QStringLiteral("Состояние сервера"), panel);
    title->setStyleSheet(QStringLiteral("font-weight: 600;"));
    header->addWidget(title);
    header->addStretch(1);
    m_statusRefreshButton =
        new QPushButton(QStringLiteral("Обновить"), panel);
    m_statusRefreshButton->setObjectName(
        QStringLiteral("adminStatusRefresh"));
    header->addWidget(m_statusRefreshButton);
    layout->addLayout(header);

    auto *card = cardFrame(panel);
    auto *grid = new QGridLayout(card);
    grid->setContentsMargins(12, 12, 12, 12);
    grid->setHorizontalSpacing(18);
    grid->setVerticalSpacing(8);
    grid->setColumnStretch(1, 1);

    auto addRow = [&](int row, const QString &label, QLabel **value,
                      const QString &objectName) {
        auto *name = new QLabel(label, card);
        name->setStyleSheet(QStringLiteral("color: palette(text);"));
        grid->addWidget(name, row, 0, Qt::AlignRight | Qt::AlignTop);
        auto *labelValue = new QLabel(QStringLiteral("—"), card);
        labelValue->setObjectName(objectName);
        labelValue->setWordWrap(true);
        labelValue->setTextInteractionFlags(
            Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
        grid->addWidget(labelValue, row, 1);
        *value = labelValue;
    };

    addRow(0, QStringLiteral("Сервер:"), &m_statusServer,
           QStringLiteral("adminStatusServer"));
    addRow(1, QStringLiteral("Версия:"), &m_statusVersion,
           QStringLiteral("adminStatusVersion"));
    addRow(2, QStringLiteral("Протокол:"), &m_statusProtocol,
           QStringLiteral("adminStatusProtocol"));
    addRow(3, QStringLiteral("Epoch:"), &m_statusEpoch,
           QStringLiteral("adminStatusEpoch"));
    addRow(4, QStringLiteral("Uptime:"), &m_statusUptime,
           QStringLiteral("adminStatusUptime"));
    addRow(5, QStringLiteral("БД:"), &m_statusDb,
           QStringLiteral("adminStatusDb"));
    addRow(6, QStringLiteral("Хранилище:"), &m_statusStorage,
           QStringLiteral("adminStatusStorage"));
    addRow(7, QStringLiteral("Диск:"), &m_statusDisk,
           QStringLiteral("adminStatusDisk"));
    addRow(8, QStringLiteral("WebSocket:"), &m_statusWs,
           QStringLiteral("adminStatusWs"));
    addRow(9, QStringLiteral("Время сервера:"), &m_statusTime,
           QStringLiteral("adminStatusTime"));
    addRow(10, QStringLiteral("Состояние:"), &m_statusState,
           QStringLiteral("adminStatusState"));

    m_statusEpoch->setStyleSheet(QStringLiteral("font-family: monospace;"));
    layout->addWidget(card);

    m_statusError = new QLabel(panel);
    m_statusError->setObjectName(QStringLiteral("adminStatusError"));
    m_statusError->setWordWrap(true);
    m_statusError->setStyleSheet(QStringLiteral("color: #EF5350;"));
    m_statusError->hide();
    layout->addWidget(m_statusError);
    layout->addWidget(mutedLabel(
        QStringLiteral("Данные берутся из публичных GET /health и "
                       "GET /server/info. Секреты и токены не показываются."),
        panel));
    layout->addStretch(1);

    connect(m_statusRefreshButton, &QPushButton::clicked, this,
            &AdminPage::requestStatus);
    return panel;
}

void AdminPage::start(const QJsonObject &user)
{
    const QString role = user.value(QStringLiteral("role")).toString();
    const QString userId = user.value(QStringLiteral("id")).toString();
    const bool wasAdmin = m_admin;
    const QString previousUser = m_currentUserId;

    m_role = role;
    m_admin = role == QStringLiteral("admin");
    m_currentUserId = userId;

    if (!m_admin) {
        clearAllData();
        m_tabs->setEnabled(false);
        m_accessLabel->setText(
            QStringLiteral("Раздел доступен только администратору. "
                           "Обратитесь к администратору сервера."));
        m_accessLabel->show();
        return;
    }

    m_tabs->setEnabled(true);
    m_accessLabel->hide();
    if (!wasAdmin || previousUser != userId) {
        clearAllData();
        m_storageLoaded = false;
    }
    updateUserActions();
}

void AdminPage::stop()
{
    m_admin = false;
    m_role.clear();
    m_currentUserId.clear();
    clearAllData();
    m_tabs->setEnabled(false);
    m_accessLabel->setText(
        QStringLiteral("Войдите как администратор, чтобы открыть раздел."));
    m_accessLabel->show();
}

bool AdminPage::isAdmin() const
{
    return m_admin;
}

QString AdminPage::currentRole() const
{
    return m_role;
}

void AdminPage::refresh()
{
    if (!m_admin) {
        return;
    }
    refreshCurrentTab();
}

void AdminPage::openTab(int index)
{
    if (!m_admin || index < 0 || index >= m_tabs->count()) {
        return;
    }
    {
        const QSignalBlocker blocker(m_tabs);
        m_tabs->setCurrentIndex(index);
    }
    refreshCurrentTab();
}

void AdminPage::refreshCurrentTab()
{
    if (!m_admin) {
        return;
    }
    switch (m_tabs->currentIndex()) {
    case UsersTab:
        requestUsers(false);
        break;
    case StorageTab:
        requestStorage();
        break;
    case AuditTab:
        requestAudit(false);
        requestStatus();
        break;
    default:
        break;
    }
}

void AdminPage::requestUsers(bool append)
{
    if (!m_admin || m_usersLoading) {
        return;
    }
    if (!append) {
        m_usersNextCursor.clear();
        m_usersNextOffset = 0;
        m_usersHasMore = false;
    }
    m_usersAppendRequest = append;
    m_usersLoading = true;
    m_usersMoreButton->setEnabled(false);
    m_usersStatus->setText(QStringLiteral("Загрузка пользователей…"));
    m_usersError->hide();
    m_api->adminListUsers(
        m_userSearch->text().trimmed(),
        m_userStatusFilter->currentData().toString(),
        m_userRoleFilter->currentData().toString(), 50,
        append ? m_usersNextCursor : QString(),
        append ? m_usersNextOffset : 0);
}

void AdminPage::handleUsersReceived(const QVector<AdminUser> &users,
                                    bool hasMore,
                                    const QString &nextCursor,
                                    int nextOffset)
{
    m_usersLoading = false;
    if (!m_usersAppendRequest) {
        m_users.clear();
        m_usersById.clear();
    }
    m_usersAppendRequest = false;

    for (const AdminUser &user : users) {
        if (!user.isValid()) {
            continue;
        }
        if (m_usersById.contains(user.id)) {
            for (AdminUser &existing : m_users) {
                if (existing.id == user.id) {
                    existing = user;
                    break;
                }
            }
        } else {
            m_users.append(user);
        }
        m_usersById.insert(user.id, user);
    }

    m_usersNextCursor = nextCursor;
    m_usersNextOffset = nextOffset;
    m_usersHasMore = hasMore;
    m_usersMoreButton->setVisible(hasMore);
    m_usersMoreButton->setEnabled(hasMore && !m_busy);
    populateUsers();
    m_usersError->hide();
    m_usersStatus->setText(
        QStringLiteral("Показано пользователей: %1%2")
            .arg(m_users.size())
            .arg(hasMore ? QStringLiteral(" (есть ещё)") : QString()));
}

void AdminPage::upsertUser(const AdminUser &user)
{
    if (!user.isValid()) {
        return;
    }
    if (m_usersById.contains(user.id)) {
        for (AdminUser &existing : m_users) {
            if (existing.id == user.id) {
                existing = user;
                break;
            }
        }
    } else {
        m_users.append(user);
    }
    m_usersById.insert(user.id, user);
    populateUsers();
}

void AdminPage::populateUsers()
{
    const QString selectedId = selectedUser().id;
    // Текущий сервер не фильтрует по role в SQL; применяем фильтр локально,
    // чтобы поведение фильтра было одинаковым для обоих вариантов API.
    const QString roleFilter = m_userRoleFilter
        ? m_userRoleFilter->currentData().toString()
        : QString();
    QVector<AdminUser> visible;
    visible.reserve(m_users.size());
    for (const AdminUser &user : m_users) {
        if (roleFilter.isEmpty() || user.role == roleFilter) {
            visible.append(user);
        }
    }
    {
        const QSignalBlocker blocker(m_usersTable);
        m_usersTable->setRowCount(0);
        m_usersTable->setRowCount(visible.size());
        for (int row = 0; row < visible.size(); ++row) {
            const AdminUser &user = visible.at(row);
            const QString contacts = QStringList{
                user.email, user.phone}
                .join(QStringLiteral(" | "));
            const QString lastSeen = user.lastSeenAtMs > 0
                ? AdminRules::formatDateTime(user.lastSeenAtMs)
                : QStringLiteral("—");

            const QStringList values{
                user.displayName(),
                user.username,
                AdminRules::roleLabel(user.role),
                AdminRules::statusLabel(user.status),
                dashIfEmpty(user.position),
                dashIfEmpty(user.workplaceName.isEmpty()
                                ? user.workplaceId
                                : user.workplaceName),
                dashIfEmpty(user.departmentName.isEmpty()
                                ? user.departmentId
                                : user.departmentName),
                dashIfEmpty(contacts),
                lastSeen,
            };
            for (int column = 0; column < values.size(); ++column) {
                auto *item = new QTableWidgetItem(values.at(column));
                if (column == 0) {
                    item->setData(Qt::UserRole, user.id);
                }
                if (column == 3 && !user.isActive()) {
                    item->setForeground(QColor(0xB3261E));
                }
                if (!user.isActive()) {
                    QFont font = item->font();
                    font.setStrikeOut(false);
                    item->setFont(font);
                }
                m_usersTable->setItem(row, column, item);
            }
            if (user.id == selectedId) {
                m_usersTable->selectRow(row);
            }
        }
    }
    updateUserActions();
}

AdminUser AdminPage::selectedUser() const
{
    if (!m_usersTable || m_usersTable->currentRow() < 0) {
        return AdminUser();
    }
    const QTableWidgetItem *item =
        m_usersTable->item(m_usersTable->currentRow(), 0);
    if (!item) {
        return AdminUser();
    }
    return m_usersById.value(item->data(Qt::UserRole).toString());
}

void AdminPage::updateUserActions()
{
    const AdminUser user = selectedUser();
    const bool hasUser = user.isValid() && m_admin;
    const bool self = hasUser && !m_currentUserId.isEmpty()
        && user.id == m_currentUserId;

    m_editUserButton->setEnabled(hasUser && !m_busy);
    m_toggleUserButton->setEnabled(hasUser && !m_busy && !self);
    m_deleteUserButton->setEnabled(hasUser && !m_busy && !self);
    m_resetPasswordButton->setEnabled(hasUser && !m_busy && !self);
    m_revokeSessionsButton->setEnabled(hasUser && !m_busy && !self);
    m_sessionsButton->setEnabled(hasUser && !m_busy);
    m_rdpInfoButton->setEnabled(hasUser && !m_busy);
    m_createUserButton->setEnabled(m_admin && !m_busy);
    m_toggleUserButton->setText(user.isActive()
                                    ? QStringLiteral("Отключить")
                                    : QStringLiteral("Включить"));

    if (!hasUser) {
        m_userSelection->setText(QStringLiteral("Пользователь не выбран."));
        m_toggleUserButton->setToolTip(QString());
        m_deleteUserButton->setToolTip(QString());
        m_resetPasswordButton->setToolTip(QString());
        m_revokeSessionsButton->setToolTip(QString());
        return;
    }

    QString details = QStringLiteral("%1 | %2 | %3")
        .arg(user.displayName(), user.username,
             AdminRules::statusLabel(user.status));
    if (!user.position.isEmpty()) {
        details += QStringLiteral(" | ") + user.position;
    }
    m_userSelection->setText(details);

    if (self) {
        const QString hint =
            QStringLiteral("Для собственной учётной записи отключение и "
                           "отзыв сессий недоступны.");
        m_toggleUserButton->setToolTip(hint);
        m_deleteUserButton->setToolTip(hint);
        m_resetPasswordButton->setToolTip(hint);
        m_revokeSessionsButton->setToolTip(hint);
    } else {
        m_toggleUserButton->setToolTip(
            user.isActive()
                ? QStringLiteral("Отключить вход и отозвать сессии")
                : QStringLiteral("Разрешить вход снова"));
        m_deleteUserButton->setToolTip(
            QStringLiteral("Удалить из списка; история сообщений сохранится"));
        m_resetPasswordButton->setToolTip(
            QStringLiteral("Задать временный пароль и отозвать все сессии"));
        m_revokeSessionsButton->setToolTip(
            QStringLiteral("Отозвать refresh-токены и закрыть WS"));
    }
}

QString AdminPage::userNameForId(const QString &userId) const
{
    if (userId.isEmpty()) {
        return QString();
    }
    const AdminUser user = m_usersById.value(userId);
    return user.isValid() ? user.displayName() : QString();
}

void AdminPage::createUser()
{
    if (!m_admin || m_busy) {
        return;
    }
    AdminUserDialog dialog(m_users, this);
    dialog.setCreateMode();
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }
    const AdminUserDraft draft = dialog.draft();
    m_usersError->hide();
    setBusy(true);
    m_api->adminCreateUser(draft, dialog.generatePassword(),
                           dialog.manualPassword());
}

void AdminPage::editSelectedUser()
{
    if (!m_admin || m_busy) {
        return;
    }
    const AdminUser user = selectedUser();
    if (!user.isValid()) {
        return;
    }
    AdminUserDialog dialog(m_users, this);
    dialog.setEditUser(user);
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }
    const QJsonObject patch = dialog.draft().toPatch(user);
    if (patch.isEmpty()) {
        statusMessage(QStringLiteral("Изменений нет."), 3000);
        return;
    }
    m_usersError->hide();
    setBusy(true);
    m_api->adminUpdateUser(user.id, patch);
}

void AdminPage::toggleSelectedUser()
{
    if (!m_admin || m_busy) {
        return;
    }
    const AdminUser user = selectedUser();
    if (!user.isValid()) {
        return;
    }
    if (user.id == m_currentUserId) {
        QMessageBox::warning(
            this, QStringLiteral("Администрирование"),
            QStringLiteral("Нельзя отключить собственную учётную запись."));
        return;
    }
    if (user.isActive()) {
        if (!confirmAction(
                this, QStringLiteral("Отключить пользователя"),
                QStringLiteral(
                    "Отключить %1?\n\nВход будет запрещён, все сессии и "
                    "WebSocket-соединения будут отозваны. Существующие "
                    "задания сохранятся.")
                    .arg(user.displayName()),
                QStringLiteral("Отключить"))) {
            return;
        }
        m_usersError->hide();
        setBusy(true);
        m_api->adminDisableUser(user.id);
    } else {
        m_usersError->hide();
        setBusy(true);
        m_api->adminEnableUser(user.id);
    }
}

void AdminPage::deleteSelectedUser()
{
    if (!m_admin || m_busy) {
        return;
    }
    const AdminUser user = selectedUser();
    if (!user.isValid()) {
        return;
    }
    if (user.id == m_currentUserId) {
        QMessageBox::warning(
            this, QStringLiteral("Удаление пользователя"),
            QStringLiteral("Нельзя удалить собственную учётную запись."));
        return;
    }
    if (!confirmAction(
            this, QStringLiteral("Удалить пользователя"),
            QStringLiteral(
                "Удалить %1 (%2)?\n\n"
                "Пользователь исчезнет из справочника и админ-списка, вход "
                "будет заблокирован, сессии и устройства удалены. История "
                "сообщений и заданий сохранится; логин освободится для "
                "повторной регистрации.")
                .arg(user.displayName(), user.username),
            QStringLiteral("Удалить"))) {
        return;
    }
    m_usersError->hide();
    setBusy(true);
    m_api->adminDeleteUser(user.id);
}

void AdminPage::resetSelectedPassword()
{
    if (!m_admin || m_busy) {
        return;
    }
    const AdminUser user = selectedUser();
    if (!user.isValid()) {
        return;
    }
    if (user.id == m_currentUserId) {
        QMessageBox::warning(
            this, QStringLiteral("Сброс пароля"),
            QStringLiteral("Пароль собственной учётной записи сбрасывайте "
                           "через смену пароля, а не админ-панель."));
        return;
    }
    if (!confirmAction(
            this, QStringLiteral("Сброс пароля"),
            QStringLiteral(
                "Сбросить пароль %1?\n\nВсе сессии пользователя будут "
                "отозваны. Новый временный пароль будет показан один раз; "
                "сотрудник обязан сменить его при входе.")
                .arg(user.displayName()),
            QStringLiteral("Сбросить"))) {
        return;
    }
    m_usersError->hide();
    setBusy(true);
    m_api->adminResetPassword(user.id, true);
}

void AdminPage::revokeSelectedSessions()
{
    if (!m_admin || m_busy) {
        return;
    }
    const AdminUser user = selectedUser();
    if (!user.isValid()) {
        return;
    }
    if (user.id == m_currentUserId) {
        QMessageBox::warning(
            this, QStringLiteral("Отзыв сессий"),
            QStringLiteral("Нельзя отозвать текущую сессию из админ-панели."));
        return;
    }
    if (!confirmAction(
            this, QStringLiteral("Отзыв сессий"),
            QStringLiteral(
                "Отозвать все сессии %1?\n\nRefresh-токены будут "
                "недействительны, открытые WebSocket-соединения закроются, "
                "пользователю придётся войти заново. Пароль не изменится.")
                .arg(user.displayName()),
            QStringLiteral("Отозвать"))) {
        return;
    }
    m_usersError->hide();
    setBusy(true);
    m_api->adminRevokeSessions(user.id);
}

void AdminPage::showSelectedSessions()
{
    if (!m_admin || m_busy) {
        return;
    }
    const AdminUser user = selectedUser();
    if (!user.isValid()) {
        return;
    }
    AdminSessionsDialog dialog(m_api, user, this);
    dialog.exec();
}

void AdminPage::showSelectedRdpInfo()
{
    if (!m_admin || m_busy) {
        return;
    }
    const AdminUser user = selectedUser();
    if (!user.isValid()) {
        return;
    }
    if (!m_rdpRequestUserId.isEmpty()) {
        return;
    }
    m_rdpRequestUserId = user.id;
    m_rdpInfoButton->setEnabled(false);
    m_api->getSupportInfo(user.id);
}

void AdminPage::showOneTimePassword(const QString &password,
                                    const QString &title)
{
    if (password.isEmpty()) {
        return;
    }
    OneTimePasswordDialog dialog(password, title, this);
    dialog.exec();
}

void AdminPage::requestStorage()
{
    if (!m_admin) {
        return;
    }
    m_storageError->hide();
    m_api->adminGetStorageSettings();
    m_api->adminGetStorageUsage();
}

void AdminPage::applyStorageSettings(const StorageSettings &settings)
{
    m_storage = settings;
    // Текущий сервер не отдаёт volume_bytes в /admin/storage; берём объём
    // тома из уже полученного usage, иначе предупреждение 80% невозможно.
    if (m_storage.volumeBytes <= 0 && m_usage.diskTotalBytes > 0) {
        m_storage.volumeBytes = m_usage.diskTotalBytes;
    }
    m_storageLoaded = settings.isValid();
    updateStorageEditors();
    updateStorageSummary();
    m_storageError->hide();
}

void AdminPage::applyStorageUsage(const StorageUsage &usage)
{
    m_usage = usage;
    if (m_storage.volumeBytes <= 0 && usage.diskTotalBytes > 0) {
        m_storage.volumeBytes = usage.diskTotalBytes;
    }
    updateStorageSummary();
}

void AdminPage::updateStorageEditors()
{
    const QSignalBlocker quotaBlocker(m_quotaSpin);
    const QSignalBlocker extraBlocker(m_extraSpin);
    const QSignalBlocker cleanupBlocker(m_cleanupSpin);

    if (m_storageLoaded) {
        m_quotaSpin->setValue(AdminRules::bytesToGib(m_storage.quotaBytes));
        m_extraSpin->setValue(
            AdminRules::bytesToGib(m_storage.dailyExtraQuotaBytes));
        m_cleanupSpin->setMaximum(
            qMax(0.001, AdminRules::bytesToGib(m_storage.quotaBytes)));
        m_cleanupSpin->setValue(
            AdminRules::bytesToGib(m_storage.cleanupBytes));
        m_quotaBytesLabel->setText(
            formatByteSize(m_storage.quotaBytes));
        m_extraBytesLabel->setText(
            formatByteSize(m_storage.dailyExtraQuotaBytes));
        m_cleanupBytesLabel->setText(
            formatByteSize(m_storage.cleanupBytes));
        m_storageQuotaLabel->setText(
            QStringLiteral(
                "Q = %1 | E = %2 | Q + E сегодня = %3 | C = %4")
                .arg(formatByteSize(m_storage.quotaBytes),
                     formatByteSize(m_storage.dailyExtraQuotaBytes),
                     formatByteSize(m_storage.quotaEffectiveToday),
                     formatByteSize(m_storage.cleanupBytes)));
    }
}

void AdminPage::updateStorageSummary()
{
    const qint64 quota = AdminRules::gibToBytes(m_quotaSpin->value());
    const qint64 extra = AdminRules::gibToBytes(m_extraSpin->value());
    const qint64 cleanup = AdminRules::gibToBytes(m_cleanupSpin->value());

    m_quotaBytesLabel->setText(formatByteSize(quota));
    m_extraBytesLabel->setText(formatByteSize(extra));
    m_cleanupBytesLabel->setText(formatByteSize(cleanup));

    const qint64 volume = m_storage.volumeBytes;
    m_storageWarning->setText(
        AdminRules::quotaVolumeWarningText(quota, extra, volume));
    m_storageWarning->setStyleSheet(
        AdminRules::quotaVolumeWarning(quota, extra, volume)
            ? QStringLiteral("color: #FFB74D;")
            : QStringLiteral("color: palette(text);"));

    QString blocked;
    if (m_usage.uploadsBlocked || m_storage.uploadsBlocked) {
        const QString reason =
            AdminRules::blockReasonLabel(m_usage.blockReason);
        blocked = QStringLiteral(
            "Новые загрузки заблокированы%1. Уменьшите занятость или "
            "запустите очистку.")
            .arg(reason.isEmpty() ? QString() : QStringLiteral(": ") + reason);
    }
    if (m_usage.protectedOverQuota) {
        blocked += (blocked.isEmpty() ? QString() : QStringLiteral("\n"))
            + QStringLiteral(
                "Защищённые файлы активных заданий больше квоты — "
                "требуется решение администратора.");
    }
    if (!m_storage.warnings.isEmpty()) {
        blocked += (blocked.isEmpty() ? QString() : QStringLiteral("\n"))
            + m_storage.warnings.join(QLatin1Char('\n'));
    }
    m_storageBlocked->setText(blocked);
    m_storageBlocked->setVisible(!blocked.isEmpty());
    m_storageBlocked->setStyleSheet(QStringLiteral("color: #EF5350;"));

    if (m_storageLoaded) {
        m_storageUsageLabel->setText(
            QStringLiteral(
                "Занято: %1 | резерв: %2 | эффективно: %3 | защищено: %4 "
                "| «Избранное»: %5 (может быть очищено)")
                .arg(formatByteSize(m_usage.usedBytes),
                     formatByteSize(m_usage.reservedBytes),
                     formatByteSize(m_usage.effectiveUsedBytes),
                     formatByteSize(m_usage.protectedBytes),
                     formatByteSize(m_usage.savedBytes)));
        m_storageDiskLabel->setText(
            QStringLiteral(
                "Диск: %1 свободно из %2 | резерв: %3 | занято томом: %4%")
                .arg(formatByteSize(m_usage.diskFreeBytes),
                     formatByteSize(m_usage.diskTotalBytes),
                     formatByteSize(m_usage.diskReserveBytes))
                .arg(qRound(m_usage.volumeUsedRatio * 100.0)));
        m_storageCleanupLabel->setText(
            QStringLiteral(
                "Последняя очистка: %1 | следующая: %2 | C: %3%4")
                .arg(AdminRules::formatDateTime(m_usage.lastCleanupAtMs),
                     AdminRules::formatDateTime(m_usage.nextCleanupAtMs),
                     formatByteSize(m_usage.cleanupBytes),
                     m_usage.cleanupRunning
                         ? QStringLiteral(" | очистка выполняется…")
                         : QString()));
    } else {
        m_storageUsageLabel->setText(
            QStringLiteral("Данные использования ещё не загружены."));
        m_storageDiskLabel->setText(QString());
        m_storageCleanupLabel->setText(
            QStringLiteral("Данные об очистке ещё не загружены."));
    }

    QString error;
    if (m_storageLoaded) {
        error = AdminRules::validateStorage(quota, extra, cleanup, volume);
        if (AdminRules::quotaVolumeWarning(quota, extra, volume)) {
            m_storageSaveButton->setToolTip(
                QStringLiteral("Q + E больше 80% тома: сервер отклонит "
                               "такие настройки."));
        } else {
            m_storageSaveButton->setToolTip(QString());
        }
    }
    m_storageSaveButton->setEnabled(
        m_admin && !m_busy && m_storageLoaded && error.isEmpty());
    m_cleanupButton->setEnabled(
        m_admin && !m_busy && m_storageLoaded && !m_usage.cleanupRunning);
    m_storageRefreshButton->setEnabled(m_admin && !m_busy);
}

bool AdminPage::collectStorageSettings(StorageSettings *settings,
                                       QString *error) const
{
    if (!settings || !m_storageLoaded) {
        if (error) {
            *error = QStringLiteral("Настройки хранилища ещё не загружены.");
        }
        return false;
    }
    StorageSettings updated = m_storage;
    updated.quotaBytes = AdminRules::gibToBytes(m_quotaSpin->value());
    updated.dailyExtraQuotaBytes =
        AdminRules::gibToBytes(m_extraSpin->value());
    updated.cleanupBytes = AdminRules::gibToBytes(m_cleanupSpin->value());

    const QString validation = AdminRules::validateStorage(
        updated.quotaBytes, updated.dailyExtraQuotaBytes,
        updated.cleanupBytes, updated.volumeBytes);
    if (!validation.isEmpty()) {
        if (error) {
            *error = validation;
        }
        return false;
    }
    *settings = updated;
    return true;
}

void AdminPage::saveStorageSettings()
{
    if (!m_admin || m_busy) {
        return;
    }
    StorageSettings updated;
    QString error;
    if (!collectStorageSettings(&updated, &error)) {
        showStorageError(error);
        return;
    }
    if (!confirmAction(
            this, QStringLiteral("Настройки хранилища"),
            QStringLiteral(
                "Сохранить Q = %1, E = %2, C = %3?\n\nЕсли Q + E меньше "
                "текущей занятости, сервер сохранит настройки, но новые "
                "загрузки будут заблокированы до очистки.")
                .arg(formatByteSize(updated.quotaBytes),
                     formatByteSize(updated.dailyExtraQuotaBytes),
                     formatByteSize(updated.cleanupBytes)),
            QStringLiteral("Сохранить"))) {
        return;
    }
    m_storageError->hide();
    setBusy(true);
    m_api->adminUpdateStorageSettings(updated);
}

void AdminPage::runCleanup()
{
    if (!m_admin || m_busy || !m_storageLoaded) {
        return;
    }
    if (!confirmAction(
            this, QStringLiteral("Очистка хранилища"),
            QStringLiteral(
                "Запустить очистку сейчас?\n\nБудут удалены самые старые "
                "незащищённые файлы, пока занятость не вернётся к квоте. "
                "Файлы активных заданий защищены. Действие попадёт в аудит."),
            QStringLiteral("Очистить"))) {
        return;
    }
    m_storageError->hide();
    m_storageRun->setText(QStringLiteral("Очистка запускается…"));
    m_storageRun->setStyleSheet(QStringLiteral("color: palette(text);"));
    setBusy(true);
    m_api->adminCleanup(QStringLiteral("Ручной запуск из desktop"));
}

void AdminPage::requestAudit(bool append)
{
    if (!m_admin || m_auditLoading) {
        return;
    }
    if (!append) {
        m_auditNextCursor.clear();
        m_auditNextOffset = 0;
        m_auditHasMore = false;
    }
    m_auditAppendRequest = append;
    m_auditLoading = true;
    m_auditMoreButton->setEnabled(false);
    m_auditStatus->setText(QStringLiteral("Загрузка журнала аудита…"));
    m_auditError->hide();

    QString fromIso;
    QString toIso;
    if (m_auditPeriodCheck->isChecked()) {
        fromIso = m_auditFrom->dateTime().toUTC().toString(Qt::ISODate);
        toIso = m_auditTo->dateTime().toUTC().toString(Qt::ISODate);
    }
    m_api->adminListAudit(
        m_auditAction->text(), m_auditActor->text(), m_auditTarget->text(),
        fromIso, toIso, m_auditLimit->value(),
        append ? m_auditNextCursor : QString(),
        append ? m_auditNextOffset : 0);
}

void AdminPage::appendAuditEntries(const QVector<AuditEntry> &entries,
                                   bool append)
{
    if (!append) {
        m_auditEntries.clear();
        m_auditById.clear();
    }
    for (const AuditEntry &entry : entries) {
        if (!entry.isValid()) {
            continue;
        }
        const QString key = !entry.id.isEmpty()
            ? entry.id
            : entry.action + QString::number(entry.tsMs);
        if (m_auditById.contains(key)) {
            continue;
        }
        m_auditById.insert(key, entry);
        m_auditEntries.append(entry);
    }
}

void AdminPage::populateAudit()
{
    m_auditTable->setRowCount(0);
    m_auditTable->setRowCount(m_auditEntries.size());
    for (int row = 0; row < m_auditEntries.size(); ++row) {
        const AuditEntry &entry = m_auditEntries.at(row);
        const QString actor = entry.actorUsername.isEmpty()
            ? (entry.actorId.isEmpty() ? QStringLiteral("—")
                                       : entry.actorId)
            : entry.actorUsername;
        const QStringList values{
            AdminRules::formatDateTime(entry.tsMs),
            actor,
            AdminRules::auditActionLabel(entry.action),
            targetDisplay(entry),
            dashIfEmpty(entry.ipAddress),
            AdminRules::auditDetailsSummary(entry.details),
        };
        for (int column = 0; column < values.size(); ++column) {
            auto *item = new QTableWidgetItem(values.at(column));
            if (column == 2) {
                item->setToolTip(entry.action);
            } else if (column == 5 && !entry.details.isEmpty()) {
                item->setToolTip(QString::fromUtf8(
                    QJsonDocument(entry.details)
                        .toJson(QJsonDocument::Indented)));
            } else if (column == 3) {
                item->setToolTip(QStringLiteral("%1 / %2")
                                     .arg(entry.targetType, entry.targetId));
            }
            m_auditTable->setItem(row, column, item);
        }
    }
}

QString AdminPage::targetDisplay(const AuditEntry &entry) const
{
    if (entry.targetType == QStringLiteral("user")
        && !entry.targetId.isEmpty()) {
        const QString name = userNameForId(entry.targetId);
        if (!name.isEmpty()) {
            return name;
        }
    }
    if (!entry.targetId.isEmpty()) {
        return entry.targetType.isEmpty()
            ? entry.targetId
            : QStringLiteral("%1: %2").arg(entry.targetType, entry.targetId);
    }
    return dashIfEmpty(entry.targetType);
}

void AdminPage::requestStatus()
{
    if (!m_admin) {
        return;
    }
    m_statusRequested = true;
    m_statusError->hide();
    m_statusState->setText(QStringLiteral("Загрузка…"));
    m_statusState->setStyleSheet(QStringLiteral("color: palette(text);"));
    m_api->adminFetchStatus();
}

void AdminPage::applyServerStatus(const AdminServerStatus &status)
{
    m_serverStatus = status;
    m_statusServer->setText(dashIfEmpty(status.name));
    m_statusVersion->setText(dashIfEmpty(status.version));
    m_statusProtocol->setText(
        status.protocol > 0 ? QString::number(status.protocol)
                            : QStringLiteral("—"));
    m_statusEpoch->setText(dashIfEmpty(status.serverEpoch));
    m_statusUptime->setText(
        status.uptimeSeconds > 0
            ? AdminRules::formatUptime(status.uptimeSeconds)
            : QStringLiteral("—"));
    m_statusDb->setText(dashIfEmpty(status.db));
    m_statusStorage->setText(dashIfEmpty(status.storage));
    m_statusDisk->setText(
        status.diskFreeBytes > 0
            ? QStringLiteral("%1 свободно")
                  .arg(formatByteSize(status.diskFreeBytes))
            : QStringLiteral("—"));
    m_statusWs->setText(
        status.websocketConnections > 0
            ? QString::number(status.websocketConnections)
            : QStringLiteral("—"));
    QString time = formatServerTime(status.time);
    if (!status.timezone.isEmpty()) {
        time += QStringLiteral(" (%1)").arg(status.timezone);
    }
    m_statusTime->setText(time);
    m_statusState->setText(
        status.status == QStringLiteral("ok")
            ? QStringLiteral("Сервер работает")
            : (status.status == QStringLiteral("degraded")
                   ? QStringLiteral("Деградация: проверьте БД и хранилище")
                   : QStringLiteral("—")));
    m_statusState->setStyleSheet(
        status.status == QStringLiteral("ok")
            ? QStringLiteral("color: #66BB6A; font-weight: 600;")
            : (status.status == QStringLiteral("degraded")
                   ? QStringLiteral("color: #FFB74D; font-weight: 600;")
                   : QStringLiteral("color: palette(text);")));
    const QString dbColor = status.db == QStringLiteral("ok")
        ? QStringLiteral("color: #66BB6A;")
        : QStringLiteral("color: #EF5350;");
    m_statusDb->setStyleSheet(dbColor);
    const QString storageColor = status.storage == QStringLiteral("ok")
        ? QStringLiteral("color: #66BB6A;")
        : (status.storage == QStringLiteral("warning")
               ? QStringLiteral("color: #FFB74D;")
               : QStringLiteral("color: #EF5350;"));
    m_statusStorage->setStyleSheet(storageColor);
}

void AdminPage::handleRequestFailed(const QString &operation,
                                    const QString &message,
                                    const QString &code, int httpStatus)
{
    if (!m_admin) {
        return;
    }

    if (operation == QStringLiteral("getSupportInfo")) {
        if (m_rdpRequestUserId.isEmpty()) {
            return;
        }
        m_rdpRequestUserId.clear();
        updateUserActions();
        m_usersError->hide();
        QMessageBox::warning(
            this, QStringLiteral("RDP"),
            QStringLiteral("Не удалось получить RDP-данные: %1")
                .arg(message));
        return;
    }

    if (!operation.startsWith(QStringLiteral("admin"))) {
        return;
    }

    if (httpStatus == 403) {
        m_admin = false;
        m_role.clear();
        clearAllData();
        m_tabs->setEnabled(false);
        m_accessLabel->setText(
            QStringLiteral("Сервер отклонил доступ: нужна роль admin. "
                           "%1")
                .arg(message));
        m_accessLabel->show();
        emit accessDenied();
        return;
    }

    setBusy(false);

    if (operation == QStringLiteral("adminStatus")
        || operation == QStringLiteral("adminStatusHealth")
        || operation == QStringLiteral("adminStatusInfo")) {
        m_statusError->setText(
            QStringLiteral("Не удалось обновить статус: %1").arg(message));
        m_statusError->show();
        return;
    }

    if (operation == QStringLiteral("adminListUserSessions")
        || operation == QStringLiteral("adminRevokeUserSession")) {
        // Ошибку показывает открытый диалог сессий; дублировать в списке
        // пользователей не нужно.
        return;
    }

    if (operation == QStringLiteral("adminListUsers")
        || operation == QStringLiteral("adminCreateUser")
        || operation == QStringLiteral("adminUpdateUser")
        || operation == QStringLiteral("adminResetPassword")
        || operation == QStringLiteral("adminRevokeSessions")
        || operation == QStringLiteral("adminDisableUser")
        || operation == QStringLiteral("adminEnableUser")) {
        m_usersLoading = false;
        showUsersError(message);
        m_usersStatus->setText(QStringLiteral("Ошибка загрузки."));
        return;
    }

    if (operation == QStringLiteral("adminGetStorageSettings")
        || operation == QStringLiteral("adminUpdateStorageSettings")
        || operation == QStringLiteral("adminGetStorageUsage")
        || operation == QStringLiteral("adminCleanup")) {
        if (code == QStringLiteral("CLEANUP_IN_PROGRESS")) {
            showStorageError(
                QStringLiteral("Очистка уже выполняется. Дождитесь "
                               "завершения и обновите данные."));
        } else {
            showStorageError(message);
        }
        if (operation == QStringLiteral("adminCleanup")) {
            m_storageRun->setText(
                QStringLiteral("Очистка не запущена: %1").arg(message));
            m_storageRun->setStyleSheet(QStringLiteral("color: #EF5350;"));
        }
        return;
    }

    if (operation == QStringLiteral("adminListAudit")) {
        m_auditLoading = false;
        m_auditMoreButton->setEnabled(false);
        showAuditError(message);
        m_auditStatus->setText(QStringLiteral("Ошибка загрузки."));
    }
}

void AdminPage::showUsersError(const QString &message)
{
    m_usersError->setText(message);
    m_usersError->setVisible(!message.isEmpty());
    updateUserActions();
}

void AdminPage::showStorageError(const QString &message)
{
    m_storageError->setText(message);
    m_storageError->setVisible(!message.isEmpty());
    updateStorageSummary();
}

void AdminPage::showAuditError(const QString &message)
{
    m_auditError->setText(message);
    m_auditError->setVisible(!message.isEmpty());
}

void AdminPage::clearAllData()
{
    m_users.clear();
    m_usersById.clear();
    m_usersNextCursor.clear();
    m_usersNextOffset = 0;
    m_usersHasMore = false;
    m_usersAppendRequest = false;
    m_usersLoading = false;
    m_rdpRequestUserId.clear();
    if (m_usersTable) {
        m_usersTable->setRowCount(0);
    }
    if (m_userSelection) {
        m_userSelection->setText(QStringLiteral("Пользователь не выбран."));
    }
    if (m_usersStatus) {
        m_usersStatus->clear();
    }
    if (m_usersError) {
        m_usersError->hide();
    }
    if (m_usersMoreButton) {
        m_usersMoreButton->hide();
    }

    m_storage = StorageSettings();
    m_usage = StorageUsage();
    m_storageLoaded = false;
    if (m_quotaSpin) {
        const QSignalBlocker quotaBlocker(m_quotaSpin);
        const QSignalBlocker extraBlocker(m_extraSpin);
        const QSignalBlocker cleanupBlocker(m_cleanupSpin);
        m_cleanupSpin->setMaximum(10240.0);
        m_quotaSpin->setValue(0.001);
        m_extraSpin->setValue(0.0);
        m_cleanupSpin->setValue(0.001);
        m_quotaBytesLabel->setText(formatByteSize(0));
        m_extraBytesLabel->setText(formatByteSize(0));
        m_cleanupBytesLabel->setText(formatByteSize(0));
        m_storageQuotaLabel->clear();
        m_storageWarning->clear();
    }
    if (m_storageUsageLabel) {
        m_storageUsageLabel->setText(
            QStringLiteral("Данные использования ещё не загружены."));
    }
    if (m_storageDiskLabel) {
        m_storageDiskLabel->clear();
    }
    if (m_storageCleanupLabel) {
        m_storageCleanupLabel->setText(
            QStringLiteral("Данные об очистке ещё не загружены."));
    }
    if (m_storageRun) {
        m_storageRun->clear();
    }
    if (m_storageBlocked) {
        m_storageBlocked->clear();
        m_storageBlocked->hide();
    }
    if (m_storageError) {
        m_storageError->hide();
    }

    m_auditEntries.clear();
    m_auditById.clear();
    m_auditNextCursor.clear();
    m_auditNextOffset = 0;
    m_auditHasMore = false;
    m_auditLoading = false;
    if (m_auditTable) {
        m_auditTable->setRowCount(0);
    }
    if (m_auditStatus) {
        m_auditStatus->clear();
    }
    if (m_auditError) {
        m_auditError->hide();
    }
    if (m_auditMoreButton) {
        m_auditMoreButton->hide();
    }

    m_serverStatus = AdminServerStatus();
    m_statusRequested = false;
    if (m_statusServer) {
        m_statusServer->setText(QStringLiteral("—"));
        m_statusVersion->setText(QStringLiteral("—"));
        m_statusProtocol->setText(QStringLiteral("—"));
        m_statusEpoch->setText(QStringLiteral("—"));
        m_statusUptime->setText(QStringLiteral("—"));
        m_statusDb->setText(QStringLiteral("—"));
        m_statusStorage->setText(QStringLiteral("—"));
        m_statusDisk->setText(QStringLiteral("—"));
        m_statusWs->setText(QStringLiteral("—"));
        m_statusTime->setText(QStringLiteral("—"));
        m_statusState->setText(QStringLiteral("—"));
        m_statusState->setStyleSheet(QStringLiteral("color: palette(text);"));
        m_statusDb->setStyleSheet(QString());
        m_statusStorage->setStyleSheet(QString());
        m_statusError->hide();
    }

    if (m_usersTable) {
        updateUserActions();
    }
}

void AdminPage::setBusy(bool busy)
{
    m_busy = busy;
    if (m_createUserButton) {
        m_createUserButton->setEnabled(m_admin && !busy);
    }
    if (m_usersRefreshButton) {
        m_usersRefreshButton->setEnabled(m_admin && !busy);
    }
    if (m_auditRefreshButton) {
        m_auditRefreshButton->setEnabled(m_admin && !busy);
    }
    if (m_storageRefreshButton) {
        m_storageRefreshButton->setEnabled(m_admin && !busy);
    }
    if (m_statusRefreshButton) {
        m_statusRefreshButton->setEnabled(m_admin && !busy);
    }
    if (m_storageSaveButton) {
        m_storageSaveButton->setEnabled(
            m_admin && !busy && m_storageLoaded);
    }
    if (m_cleanupButton) {
        m_cleanupButton->setEnabled(
            m_admin && !busy && m_storageLoaded
            && !m_usage.cleanupRunning);
    }
    updateUserActions();
}
