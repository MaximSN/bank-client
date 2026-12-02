# ER-модель базы данных — bank-client

ER-модель отражает согласованную логическую структуру единой SQLite-базы проекта.

## Цветовая легенда

- **Голубой** — пользователи и клиентские данные.
- **Фиолетовый** — роли, операции и полномочия.
- **Зелёный** — банковские продукты: типы счетов, счета и карты.
- **Жёлтый** — денежные операции.
- **Серый** — журналы и системная информация.

Используется светлая тема Mermaid с тёмным текстом и контрастными границами. Цвет текста задан отдельно, чтобы избежать белого текста на светло-голубом фоне.

## 1. ER-диаграмма

```mermaid
%%{init: {"theme":"base","themeVariables":{"background":"#FFFFFF","primaryColor":"#E8EEF7","primaryTextColor":"#172033","primaryBorderColor":"#52657A","lineColor":"#52657A","secondaryColor":"#EDE9FE","tertiaryColor":"#F1F5F9","fontFamily":"Arial","fontSize":"13px","entityBkgColor":"#F8FAFC","entityBorderColor":"#475569","entityTextColor":"#172033","attributeBackgroundColor":"#FFFFFF","attributeBorderColor":"#CBD5E1","attributeTextColor":"#172033","labelBackgroundColor":"#FFFFFF","labelTextColor":"#172033","relationColor":"#475569"}}}%%
erDiagram
    ROLES ||--o{ USERS : "назначается"
    ROLES ||--o{ ROLE_OPERATIONS : "имеет права"
    OPERATIONS ||--o{ ROLE_OPERATIONS : "разрешена ролям"

    USERS ||--o| CLIENTS : "профиль клиента"
    CLIENTS ||--o{ ACCOUNTS : "владеет"
    ACCOUNT_TYPES ||--o{ ACCOUNTS : "тип счета"
    ACCOUNT_TYPES ||--o{ ACCOUNT_TYPE_OPERATIONS : "ограничивает"
    OPERATIONS ||--o{ ACCOUNT_TYPE_OPERATIONS : "разрешена типу"
    ACCOUNTS ||--o| CARDS : "обслуживается картой"

    USERS ||--o{ TRANSACTIONS : "инициирует"
    CLIENTS ||--o{ TRANSACTIONS : "от имени клиента"
    ACCOUNTS ||--o{ TRANSACTIONS : "счет отправителя"
    ACCOUNTS ||--o{ TRANSACTIONS : "счет получателя"
    TRANSACTIONS ||--o{ TRANSACTIONS : "обратные операции"

    USERS ||--o{ ACTION_LOGS : "выполняет действия"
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
        BOOLEAN must_change_password
        DATETIME created_at
    }

    CLIENTS {
        INTEGER id PK
        INTEGER user_id FK,UK
        TEXT full_name
        DATE birth_date
        TEXT phone
        TEXT email
    }

    OPERATIONS {
        INTEGER id PK
        TEXT code UK
        TEXT name
        TEXT category
        TEXT description
        BOOLEAN is_active
    }

    ROLE_OPERATIONS {
        INTEGER id PK
        INTEGER role_id FK
        INTEGER operation_id FK
        BOOLEAN is_allowed
    }

    ACCOUNT_TYPES {
        INTEGER id PK
        TEXT code UK
        TEXT name
        BOOLEAN allow_negative_balance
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
        DATETIME opened_at
        DATETIME closed_at
    }

    CARDS {
        INTEGER id PK
        INTEGER account_id FK,UK
        TEXT card_number UK
        DATE expires_at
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
        DATETIME created_at
        DATETIME completed_at
    }

    ACTION_LOGS {
        INTEGER id PK
        INTEGER user_id FK
        TEXT operation_code
        TEXT description
        DATETIME created_at
    }

    SECURITY_LOGS {
        INTEGER id PK
        INTEGER user_id FK
        TEXT event_type
        TEXT description
        DATETIME created_at
    }

    SCHEMA_VERSION {
        INTEGER version PK
        DATETIME applied_at
    }
```

## 2. Таблицы и назначение

| Таблица | Назначение |
|---|---|
| `roles` | Справочник трёх ролей: клиент, сотрудник, администратор |
| `users` | Учётные записи всех пользователей |
| `clients` | Персональные данные клиентов |
| `operations` | Справочник всех действий приложения |
| `role_operations` | Разрешения операций для ролей |
| `account_types` | Четыре типа счетов и параметры лимитов |
| `account_type_operations` | Разрешённые денежные операции для типов счетов |
| `accounts` | Банковские счета клиентов |
| `cards` | Дебетовые карты |
| `transactions` | История денежных операций |
| `action_logs` | Журнал действий пользователей |
| `security_logs` | Журнал событий безопасности |
| `schema_version` | Версия схемы SQLite |

## 3. Кардинальности и правила связей

### Пользователи и роли
- Одна роль назначается многим пользователям.
- Каждый пользователь имеет одну роль.
- Пользователь может иметь ноль или одну запись в `clients`.
- Клиентская запись связана ровно с одной учётной записью.
- Сотрудники и администраторы не имеют клиентского профиля.

### Роли и операции
- Роль может иметь разрешения на множество операций.
- Одна операция может быть разрешена нескольким ролям.
- `role_operations` — таблица многие-ко-многим.
- Пара `(role_id, operation_id)` уникальна.
- `is_allowed` хранит разрешение/запрет.
- Проверка прав выполняется в бизнес-логике при каждом вызове действия.
- Начальные данные поставляются разработчиком; интерфейс изменения прав в первой версии отсутствует.

### Типы счетов и операции
- Один тип счёта может разрешать несколько денежных операций.
- Одна денежная операция может быть разрешена нескольким типам счетов.
- `account_type_operations` — отдельная связующая таблица многие-ко-многим.
- Пара `(account_type_id, operation_id)` уникальна.
- Запрет типа счёта на операцию нельзя обойти полномочиями сотрудника или администратора.

### Клиенты, счета и карты
- Один клиент может иметь несколько счетов.
- Каждый счёт принадлежит одному клиенту.
- Один счёт может иметь ноль или одну карту.
- `cards.account_id` уникален.
- Закрытый счёт закрывает связанную карту.
- Отдельная блокировка карты не блокирует сам счёт.

### Денежные операции
- Инициатор операции — пользователь из `users`.
- Для операции сотрудника `client_id` указывает клиента, от имени которого она выполняется.
- Счёт отправителя и счёт получателя — ссылки на `accounts`; для внешнего платежа одна или обе ссылки могут отсутствовать в зависимости от вида операции.
- `reversal_of_id` указывает на исходную операцию для обратной операции.
- Выполненные операции неизменяемы.
- Отклонённые и отменённые операции также остаются в истории.

## 4. Важные ограничения БД

Рекомендуемые ограничения и индексы:
- уникальный индекс на `users.login`;
- уникальный индекс на `roles.code`;
- уникальный индекс на `operations.code`;
- уникальный индекс на `account_types.code`;
- уникальный индекс на `accounts.account_number`;
- уникальный индекс на `cards.card_number`;
- уникальность `clients.user_id`;
- уникальность `cards.account_id`;
- уникальность пары `role_operations(role_id, operation_id)`;
- уникальность пары `account_type_operations(account_type_id, operation_id)`;
- внешние ключи SQLite должны быть включены через `PRAGMA foreign_keys = ON`;
- денежные значения хранятся целыми копейками;
- удаление банковских сущностей и истории, нарушающее аудит и связи, запрещается.

## 5. Лимиты

Суточные лимиты не хранятся отдельными изменяемыми счётчиками. Они рассчитываются по записям `transactions` со статусом «выполнена» за текущие календарные сутки локального времени системы.

Лимиты применяются совокупно ко всем счетам клиента. Неуспешные, созданные и отменённые операции не расходуют лимит.

## 6. Журналы и история статусов

Отдельная таблица `status_history` не создаётся. Изменения статусов счетов и карт, инициаторы и причины фиксируются в `action_logs`.

Технический журнал ошибок хранится в отдельном текстовом файле, а не в SQLite. Он не должен содержать пароли, хеши, персональные данные и платёжные реквизиты.

## 7. Неизменяемость операций

Выполненная операция не редактируется и не удаляется. Исправление выполняется отдельной обратной операцией с заполненным `reversal_of_id`. В первой версии согласована полная обратная операция; частичные возвраты не входят в подтверждённый объём.

Балансовые изменения, запись транзакции и фиксация результата должны выполняться атомарно в одной транзакции SQLite. При ошибке изменения откатываются.

## 8. Примечания к физической реализации

Эта диаграмма — логическая ER-модель. При подготовке SQL-схемы необходимо дополнительно определить:
- точные типы и CHECK-ограничения SQLite;
- правила NULL для разных типов транзакций;
- поведение внешних ключей при закрытии/блокировке и при удалении;
- индексы для поиска по ФИО, телефону, e-mail, номеру карты и номеру счёта;
- хранение времени и временную зону;
- защиту неизменяемости выполненных операций;
- версионирование схемы и процедуру инициализации.

Подробные бизнес-требования находятся в [техническом задании](TZ.md).
