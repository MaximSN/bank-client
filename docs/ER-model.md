# ER-модель базы данных — bank-client

Документ описывает фактическую логическую структуру SQLite, реализованную в проекте. Физические определения таблиц находятся в `src/database_migrations.cpp`. Версия схемы приложения — **4**.

## 1. ER-диаграмма

```mermaid
%%{init: {"theme":"base","themeVariables":{"background":"#FFFFFF","primaryColor":"#E8EEF7","primaryTextColor":"#172033","primaryBorderColor":"#52657A","lineColor":"#52657A","secondaryColor":"#EDE9FE","tertiaryColor":"#F1F5F9","fontFamily":"Arial","fontSize":"13px","entityBkgColor":"#F8FAFC","entityBorderColor":"#475569","entityTextColor":"#172033","attributeBackgroundColor":"#FFFFFF","attributeBorderColor":"#CBD5E1","attributeTextColor":"#172033","labelBackgroundColor":"#FFFFFF","labelTextColor":"#172033","relationColor":"#475569"}}}%%
erDiagram
    ROLES ||--o{ USERS : "назначается"
    USERS ||--o| CLIENTS : "профиль"
    ROLES ||--o{ ROLE_OPERATIONS : "права роли"
    OPERATIONS ||--o{ ROLE_OPERATIONS : "разрешения"
    ACCOUNT_TYPES ||--o{ ACCOUNT_TYPE_OPERATIONS : "политика"
    OPERATIONS ||--o{ ACCOUNT_TYPE_OPERATIONS : "разрешения типа"
    CLIENTS ||--o{ ACCOUNTS : "владеет"
    ACCOUNT_TYPES ||--o{ ACCOUNTS : "тип"
    ACCOUNTS ||--o{ CARDS : "карты"
    ACCOUNTS ||--o{ ACCOUNT_CLOSE_REQUESTS : "запросы закрытия"
    CLIENTS ||--o{ ACCOUNT_CLOSE_REQUESTS : "подаёт"
    USERS ||--o{ ACCOUNT_CLOSE_REQUESTS : "обрабатывает"
    USERS ||--o{ TRANSACTIONS : "инициирует"
    CLIENTS ||--o{ TRANSACTIONS : "от имени клиента"
    ACCOUNTS ||--o{ TRANSACTIONS : "источник"
    ACCOUNTS ||--o{ TRANSACTIONS : "получатель"
    TRANSACTIONS ||--o{ TRANSACTIONS : "сторно"
    USERS ||--o{ ACTION_LOGS : "действия"
    USERS ||--o{ SECURITY_LOGS : "события безопасности"

    ROLES {
        INTEGER id PK
        TEXT code UK
        TEXT name
        TEXT description
    }
    USERS {
        INTEGER id PK
        INTEGER role_id FK
        TEXT login UK
        TEXT password_hash
        TEXT status
        INTEGER failed_login_attempts
        INTEGER must_change_password
        TEXT created_at
    }
    CLIENTS {
        INTEGER id PK
        INTEGER user_id FK,UK
        TEXT full_name
        TEXT birth_date
        TEXT phone
        TEXT email
    }
    OPERATIONS {
        INTEGER id PK
        TEXT code UK
        TEXT name
        TEXT category
        TEXT description
        INTEGER is_active
    }
    ROLE_OPERATIONS {
        INTEGER id PK
        INTEGER role_id FK
        INTEGER operation_id FK
        INTEGER is_allowed
    }
    ACCOUNT_TYPES {
        INTEGER id PK
        TEXT code UK
        TEXT name
        INTEGER allow_negative_balance
        INTEGER max_operation_amount_kopecks
        INTEGER daily_withdrawal_limit_kopecks
        INTEGER daily_transfer_limit_kopecks
    }
    ACCOUNT_TYPE_OPERATIONS {
        INTEGER id PK
        INTEGER account_type_id FK
        INTEGER operation_id FK
    }
    ACCOUNTS {
        INTEGER id PK
        INTEGER client_id FK
        INTEGER account_type_id FK
        TEXT account_number UK
        INTEGER balance_kopecks
        TEXT currency
        TEXT status
        TEXT opened_at
        TEXT closed_at
    }
    ACCOUNT_CLOSE_REQUESTS {
        INTEGER id PK
        INTEGER account_id FK
        INTEGER client_id FK
        TEXT status
        TEXT created_at
        TEXT processed_at
        INTEGER processed_by_user_id FK
    }
    CARDS {
        INTEGER id PK
        INTEGER account_id FK
        TEXT card_number UK
        TEXT expires_at
        TEXT status
        TEXT block_reason
        TEXT block_description
        INTEGER blocked_by_user_id FK
    }
    TRANSACTIONS {
        INTEGER id PK
        TEXT type
        INTEGER amount_kopecks
        INTEGER source_account_id FK
        INTEGER destination_account_id FK
        INTEGER initiator_user_id FK
        INTEGER client_id FK
        INTEGER reversal_of_id FK
        TEXT recipient_details
        TEXT status
        TEXT description
        TEXT rejection_reason
        TEXT created_at
        TEXT completed_at
    }
    ACTION_LOGS {
        INTEGER id PK
        INTEGER user_id FK
        TEXT operation_code
        TEXT description
        TEXT created_at
    }
    SECURITY_LOGS {
        INTEGER id PK
        INTEGER user_id FK
        TEXT event_type
        TEXT description
        TEXT created_at
    }
    SCHEMA_VERSION {
        INTEGER version PK
        TEXT applied_at
    }
```

## 2. Таблицы и назначение

| Таблица | Назначение |
|---|---|
| `roles` | Роли: клиент, сотрудник, администратор |
| `users` | Учётные записи, состояние входа и хеш пароля |
| `clients` | Персональные данные клиента, связанные с учётной записью |
| `operations` | Реестр операций приложения и признак активности |
| `role_operations` | Матрица разрешений ролей на операции |
| `account_types` | Типы счетов и финансовые лимиты |
| `account_type_operations` | Разрешённые денежные операции для каждого типа счёта |
| `accounts` | Счета клиентов, балансы и статусы |
| `cards` | Карты клиентов; к одному счёту может быть привязано несколько карт |
| `account_close_requests` | Заявки клиентов на закрытие счетов и их обработка |
| `transactions` | Денежные операции, статусы и связи сторно |
| `action_logs` | Неизменяемый журнал действий |
| `security_logs` | Неизменяемый журнал событий безопасности |
| `schema_version` | История применённых версий схемы |

## 3. Кардинальности и правила связей

### Пользователи, роли и клиентские карточки
- Каждая учётная запись относится ровно к одной роли; роль может быть назначена многим пользователям.
- У пользователя может быть ноль или одна карточка клиента. У каждой карточки ровно одна учётная запись; `clients.user_id` уникален.
- Сотрудники и администраторы не имеют клиентской карточки.
- Администратор управляет учётными записями и полномочиями, но не получает доступ к клиентским банковским данным.

### Роли и операции
- `role_operations` связывает роли и операции отношением многие-ко-многим.
- Пара `(role_id, operation_id)` уникальна; `is_allowed` хранит разрешение.
- `operations.is_active` позволяет отключать зарегистрированную операцию.
- Меню строится по JSON-конфигурации из INI. При отображении скрываются запрещённые/неактивные пункты и пустые группы.
- Проверка полномочий обязательна также внутри бизнес-операции; скрытие пункта меню не является механизмом защиты.
- Администратор может просматривать и изменять матрицу разрешений и активность операций.

### Типы счетов и операции
- `account_type_operations` связывает типы счетов с денежными операциями отношением многие-ко-многим.
- Пара `(account_type_id, operation_id)` уникальна.
- Ограничения типа счёта на операцию и отрицательный баланс нельзя обходить правами сотрудника.

### Клиенты, счета, карты и заявки
- Клиент может иметь несколько счетов; каждый счёт принадлежит одному клиенту.
- Каждый счёт относится к одному типу счёта.
- У счёта может быть ноль или несколько карт; `cards.account_id` не уникален.
- Для одного счёта может существовать несколько заявок закрытия, но одновременно допускается только одна заявка со статусом `pending` (частичный уникальный индекс).
- Заявка связана с конкретными счётом и клиентом. После обработки сохраняются статус, время и пользователь-обработчик.
- Блокировка счёта блокирует связанную карту; закрытие счёта закрывает карту. Отдельная блокировка карты не блокирует счёт.

### Денежные операции
- Каждая операция имеет инициатора из `users`; `client_id` указывает клиента, от имени которого выполнялась операция, если применимо.
- Счета источника и назначения ссылаются на `accounts`; для внешних виртуальных платежей ссылки могут отсутствовать в зависимости от вида операции.
- `reversal_of_id` ссылается на исходную операцию при сторнировании.
- Денежные суммы хранятся целыми копейками. Внешние платежи моделируются внутри приложения, без реального платёжного шлюза.
- Отклонённые и отменённые операции сохраняются в истории.

## 4. Ограничения и индексы

Физическая схема задаёт:
- уникальность логина, кодов ролей/операций/типов счетов, номеров счетов и карт;
- уникальность `clients.user_id`, номеров карт и пар в таблицах разрешений;
- CHECK-ограничения для статусов пользователей, счетов, карт, заявок и транзакций;
- положительную сумму транзакции;
- валюту счёта только `RUB`;
- внешние ключи SQLite;
- индексы для поиска клиентов по ФИО, телефону и e-mail;
- индексы истории транзакций по клиенту/дате и статусу/дате;
- частичный уникальный индекс одной активной заявки на закрытие счёта.

При открытии БД приложение включает `PRAGMA foreign_keys=ON`; используется режим WAL и busy timeout 5000 мс. Денежные значения представлены целыми копейками.

## 5. Лимиты и история

Суточные лимиты рассчитываются по успешно выполненным операциям за локальные календарные сутки и применяются совокупно ко всем счетам клиента. Созданные, отклонённые и отменённые операции лимиты не расходуют. Сотрудник может обойти лимит максимальной суммы и суточный лимит с обязательным пояснением; ограничения отрицательного баланса и политики типа счёта обходить нельзя.

## 6. Журналы и неизменяемость

- Отдельная таблица истории статусов счетов/карт не используется; действия фиксируются в `action_logs`.
- `action_logs` и `security_logs` защищены триггерами от UPDATE и DELETE.
- Транзакции защищены триггерами от удаления и от изменения после выхода из статуса `created`; разрешённые изменения незавершённой операции ограничены полями результата.
- Сторно создаётся отдельной операцией со ссылкой `reversal_of_id`; исходная завершённая операция остаётся неизменной.
- Технический журнал ошибок хранится в текстовом файле, вне SQLite.

## 7. Версионирование схемы

Текущая ожидаемая версия схемы — **4**. Таблица `schema_version` фиксирует применённые версии. Структуру БД создаёт и обновляет отдельная программа `bank-client-db-migrate`; основное приложение только проверяет соответствие версии и не выполняет DDL/миграции при запуске.

Перед обновлением БД следует иметь резервную копию. До отдельной проверки исторической последовательности миграций не запускать мигратор на рабочей базе только ради проверки. Режим `--check` предназначен для чтения версии без изменений.

Подробные бизнес-требования находятся в [техническом задании](TZ.md).

## 8. Изменения версии 4

Миграция версии 4 снимает ограничение уникальности `cards.account_id`: теперь один счёт может иметь несколько карт. Существующие записи карт переносятся без изменения их идентификаторов, номеров, статусов и причин блокировки.

В таблице `operations` добавляются унифицированные коды `client.view`, `transaction.view`, `card.block` и `transaction.create`. Старые парные коды own/any деактивируются, но сохраняются в справочнике для аудита истории прав. Область данных не хранится в матрице прав и определяется ролью в бизнес-логике.
