#include "database_migrations.hpp"
#include "database_version.hpp"
#include "auth.hpp"
#include <filesystem>
#include <sqlite3.h>
#include <stdexcept>
#include <string>

// Низкоуровневые операции схемы и миграции изолированы от интерфейса приложения.
namespace {
// Выполняет SQL-команду целиком и преобразует ошибку SQLite в исключение приложения.
void execute(sqlite3* db, const char* sql) {
    char* error = nullptr;
    if (sqlite3_exec(db, sql, nullptr, nullptr, &error) != SQLITE_OK) {
        std::string message = error ? error : "SQLite error";
        sqlite3_free(error);
        throw std::runtime_error(message);
    }
}

// Проверяет наличие таблицы в системном каталоге SQLite.
bool table_exists(sqlite3* db, const char* name) {
    sqlite3_stmt* statement = nullptr;
    if (sqlite3_prepare_v2(db, "SELECT 1 FROM sqlite_master WHERE type='table' AND name=?", -1, &statement, nullptr) != SQLITE_OK)
        throw std::runtime_error("Не удалось проверить структуру базы данных");
    sqlite3_bind_text(statement, 1, name, -1, SQLITE_STATIC);
    const bool exists = sqlite3_step(statement) == SQLITE_ROW;
    sqlite3_finalize(statement);
    return exists;
}

// Читает текущую версию схемы из служебной таблицы schema_version.
int version_from_open_database(sqlite3* db) {
    if (!table_exists(db, "schema_version")) return 0;
    sqlite3_stmt* statement = nullptr;
    if (sqlite3_prepare_v2(db, "SELECT COALESCE(MAX(version),0) FROM schema_version", -1, &statement, nullptr) != SQLITE_OK)
        throw std::runtime_error("Не удалось прочитать версию базы данных");
    const int result = sqlite3_step(statement) == SQLITE_ROW ? sqlite3_column_int(statement, 0) : 0;
    sqlite3_finalize(statement);
    return result;
}

// Создаёт исходную модель банка: пользователей, роли, клиентов, счета, карты, операции и журналы.
void create_initial_schema(sqlite3* db) {
    execute(db, R"SQL(
CREATE TABLE roles(id INTEGER PRIMARY KEY, code TEXT NOT NULL UNIQUE, name TEXT NOT NULL, description TEXT);
CREATE TABLE users(id INTEGER PRIMARY KEY, role_id INTEGER NOT NULL REFERENCES roles(id), login TEXT NOT NULL UNIQUE, password_hash TEXT NOT NULL, status TEXT NOT NULL CHECK(status IN ('active','blocked')) DEFAULT 'active', failed_login_attempts INTEGER NOT NULL DEFAULT 0, must_change_password INTEGER NOT NULL DEFAULT 0, created_at TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP);
CREATE TABLE clients(id INTEGER PRIMARY KEY, user_id INTEGER NOT NULL UNIQUE REFERENCES users(id), full_name TEXT NOT NULL, birth_date TEXT NOT NULL, phone TEXT NOT NULL, email TEXT NOT NULL);
CREATE TABLE operations(id INTEGER PRIMARY KEY, code TEXT NOT NULL UNIQUE, name TEXT NOT NULL, category TEXT NOT NULL, description TEXT, is_active INTEGER NOT NULL DEFAULT 1);
CREATE TABLE role_operations(id INTEGER PRIMARY KEY, role_id INTEGER NOT NULL REFERENCES roles(id), operation_id INTEGER NOT NULL REFERENCES operations(id), is_allowed INTEGER NOT NULL CHECK(is_allowed IN (0,1)), UNIQUE(role_id,operation_id));
CREATE TABLE account_types(id INTEGER PRIMARY KEY, code TEXT NOT NULL UNIQUE, name TEXT NOT NULL, allow_negative_balance INTEGER NOT NULL CHECK(allow_negative_balance IN (0,1)), max_operation_amount_kopecks INTEGER, daily_withdrawal_limit_kopecks INTEGER, daily_transfer_limit_kopecks INTEGER);
CREATE TABLE account_type_operations(id INTEGER PRIMARY KEY, account_type_id INTEGER NOT NULL REFERENCES account_types(id), operation_id INTEGER NOT NULL REFERENCES operations(id), UNIQUE(account_type_id,operation_id));
CREATE TABLE accounts(id INTEGER PRIMARY KEY, client_id INTEGER NOT NULL REFERENCES clients(id), account_type_id INTEGER NOT NULL REFERENCES account_types(id), account_number TEXT NOT NULL UNIQUE, balance_kopecks INTEGER NOT NULL DEFAULT 0, currency TEXT NOT NULL DEFAULT 'RUB' CHECK(currency='RUB'), status TEXT NOT NULL CHECK(status IN ('active','blocked','closed')), opened_at TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP, closed_at TEXT);
CREATE TABLE account_close_requests(id INTEGER PRIMARY KEY, account_id INTEGER NOT NULL REFERENCES accounts(id), client_id INTEGER NOT NULL REFERENCES clients(id), status TEXT NOT NULL CHECK(status IN ('pending','completed','rejected')), created_at TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP, processed_at TEXT, processed_by_user_id INTEGER REFERENCES users(id));
CREATE TABLE cards(id INTEGER PRIMARY KEY, account_id INTEGER NOT NULL REFERENCES accounts(id), card_number TEXT NOT NULL UNIQUE, expires_at TEXT NOT NULL, status TEXT NOT NULL CHECK(status IN ('active','blocked','closed')), block_reason TEXT, block_description TEXT, blocked_by_user_id INTEGER REFERENCES users(id));
CREATE TABLE transactions(id INTEGER PRIMARY KEY, type TEXT NOT NULL, amount_kopecks INTEGER NOT NULL CHECK(amount_kopecks > 0), source_account_id INTEGER REFERENCES accounts(id), destination_account_id INTEGER REFERENCES accounts(id), initiator_user_id INTEGER NOT NULL REFERENCES users(id), client_id INTEGER REFERENCES clients(id), reversal_of_id INTEGER REFERENCES transactions(id), recipient_details TEXT, status TEXT NOT NULL CHECK(status IN ('created','completed','rejected','cancelled')), description TEXT, rejection_reason TEXT, created_at TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP, completed_at TEXT);
CREATE TABLE action_logs(id INTEGER PRIMARY KEY, user_id INTEGER REFERENCES users(id), operation_code TEXT NOT NULL, description TEXT NOT NULL, created_at TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP);
CREATE TABLE security_logs(id INTEGER PRIMARY KEY, user_id INTEGER REFERENCES users(id), event_type TEXT NOT NULL, description TEXT NOT NULL, created_at TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP);
CREATE TABLE schema_version(version INTEGER PRIMARY KEY, applied_at TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP);
CREATE INDEX idx_clients_full_name ON clients(full_name);
CREATE INDEX idx_clients_phone ON clients(phone);
CREATE INDEX idx_clients_email ON clients(email);
CREATE INDEX idx_transactions_client_date ON transactions(client_id,created_at);
CREATE INDEX idx_transactions_status_date ON transactions(status,created_at);
CREATE UNIQUE INDEX idx_close_request_pending ON account_close_requests(account_id) WHERE status='pending';
CREATE TRIGGER transactions_immutable_update BEFORE UPDATE ON transactions
WHEN OLD.status <> 'created'
 OR NEW.type IS NOT OLD.type
 OR NEW.amount_kopecks IS NOT OLD.amount_kopecks
 OR NEW.source_account_id IS NOT OLD.source_account_id
 OR NEW.destination_account_id IS NOT OLD.destination_account_id
 OR NEW.initiator_user_id IS NOT OLD.initiator_user_id
 OR NEW.client_id IS NOT OLD.client_id
 OR NEW.reversal_of_id IS NOT OLD.reversal_of_id
 OR NEW.recipient_details IS NOT OLD.recipient_details
 OR NEW.description IS NOT OLD.description
 OR NEW.rejection_reason IS NOT OLD.rejection_reason
BEGIN SELECT RAISE(ABORT,'transaction history is immutable'); END;
CREATE TRIGGER transactions_immutable_delete BEFORE DELETE ON transactions
BEGIN SELECT RAISE(ABORT,'transaction history cannot be deleted'); END;
CREATE TRIGGER action_logs_immutable_update BEFORE UPDATE ON action_logs
BEGIN SELECT RAISE(ABORT,'action logs are immutable'); END;
CREATE TRIGGER action_logs_immutable_delete BEFORE DELETE ON action_logs
BEGIN SELECT RAISE(ABORT,'action logs cannot be deleted'); END;
CREATE TRIGGER security_logs_immutable_update BEFORE UPDATE ON security_logs
BEGIN SELECT RAISE(ABORT,'security logs are immutable'); END;
CREATE TRIGGER security_logs_immutable_delete BEFORE DELETE ON security_logs
BEGIN SELECT RAISE(ABORT,'security logs cannot be deleted'); END;
)SQL");

    execute(db, "INSERT INTO roles(code,name,description) VALUES('client','Клиент','Клиент банка'),('employee','Сотрудник','Сотрудник банка'),('admin','Администратор','Администратор системы');");
    execute(db, R"SQL(
INSERT INTO operations(code,name,category) VALUES
('client.create','Создание клиента','clients'),('account.close_request','Запрос закрытия счёта','accounts'),('client.view_own','Просмотр своей карточки','clients'),('client.view_any','Просмотр карточки клиента','clients'),('client.update','Редактирование клиента','clients'),
('account.open','Открытие счёта','accounts'),('account.close','Закрытие счёта','accounts'),('account.block','Блокировка счёта','accounts'),('account.unblock','Разблокировка счёта','accounts'),
('card.issue','Выпуск карты','cards'),('card.block_own','Блокировка своей карты','cards'),('card.block_any','Блокировка карты клиента','cards'),('card.unblock','Разблокировка карты','cards'),('card.close','Закрытие карты','cards'),
('transaction.deposit','Пополнение','transactions'),('transaction.withdraw','Списание','transactions'),('transaction.transfer_own','Перевод между своими счетами','transactions'),('transaction.transfer_internal','Внутренний перевод','transactions'),('transaction.external_card','Платёж по карте','transactions'),('transaction.external_details','Платёж по реквизитам','transactions'),('transaction.reverse','Обратная операция','transactions'),('transaction.cancel','Отмена созданной операции','transactions'),('transaction.view_own','Просмотр своей истории','transactions'),('transaction.view_all','Просмотр истории всех клиентов','transactions'),
('user.change_password','Смена собственного пароля','users'),('user.password_reset','Сброс пароля пользователя','users'),('user.manage','Управление учётными записями','users'),('user.create_employee','Создание сотрудника','users'),('user.create_admin','Создание администратора','users'),('user.block','Блокировка пользователя','users'),('user.unblock','Разблокировка пользователя','users'),('user.change_role','Изменение роли','users'),('audit.view','Просмотр журнала действий','logs'),('security_log.view','Просмотр журнала безопасности','logs'),('permissions.manage','Управление доступными операциями и правами','users');
INSERT INTO account_types(code,name,allow_negative_balance,max_operation_amount_kopecks,daily_withdrawal_limit_kopecks,daily_transfer_limit_kopecks) VALUES('current','Текущий',0,50000000,100000000,50000000),('savings','Накопительный',0,30000000,50000000,30000000),('deposit','Депозитный',0,100000000,0,0),('credit','Кредитный',1,30000000,50000000,20000000);
INSERT INTO role_operations(role_id,operation_id,is_allowed)
SELECT r.id,o.id,CASE
WHEN r.code='client' AND o.code IN ('client.view_own','card.block_own','transaction.deposit','transaction.withdraw','transaction.transfer_own','transaction.transfer_internal','transaction.external_card','transaction.external_details','transaction.view_own','account.close_request','user.change_password','transaction.cancel') THEN 1
WHEN r.code='employee' AND o.code IN ('client.create','client.view_any','client.update','account.open','account.close','account.block','account.unblock','card.issue','card.block_any','card.unblock','card.close','transaction.deposit','transaction.withdraw','transaction.transfer_own','transaction.transfer_internal','transaction.external_card','transaction.external_details','transaction.reverse','transaction.cancel','transaction.view_all','user.change_password') THEN 1
WHEN r.code='admin' AND o.code IN ('user.manage','user.password_reset','user.create_employee','user.create_admin','user.block','user.unblock','user.change_role','user.change_password','audit.view','security_log.view','permissions.manage') THEN 1
ELSE 0 END FROM roles r CROSS JOIN operations o;
INSERT INTO schema_version(version) VALUES(1);
)SQL");
}

// Миграция 3: расширяет структуру для правил доступа и ограничений банковских операций.
void apply_migration_3(sqlite3* db) {
    execute(db, R"SQL(
UPDATE operations SET name='Сброс пароля пользователя' WHERE code='user.password_reset';
UPDATE role_operations SET is_allowed=0
WHERE role_id=(SELECT id FROM roles WHERE code='employee')
AND operation_id IN (SELECT id FROM operations WHERE code IN ('user.password_reset','user.block','user.unblock'));
UPDATE role_operations SET is_allowed=1
WHERE role_id=(SELECT id FROM roles WHERE code='admin')
AND operation_id IN (SELECT id FROM operations WHERE code IN ('user.manage','user.password_reset','user.create_employee','user.create_admin','user.block','user.unblock','user.change_role','user.change_password','audit.view','security_log.view','permissions.manage'));
UPDATE role_operations SET is_allowed=0
WHERE role_id=(SELECT id FROM roles WHERE code='admin')
AND operation_id IN (SELECT id FROM operations WHERE category IN ('accounts','cards'));
INSERT INTO schema_version(version) VALUES(3);
)SQL");
}

// Миграция 4: вводит единые права, клиентские операции и правила блокировок счетов и карт.
void apply_migration_4(sqlite3* db) {
    execute(db, R"SQL(
INSERT INTO operations(code,name,category)
SELECT 'client.view','Просмотр карточки клиента','clients'
WHERE NOT EXISTS(SELECT 1 FROM operations WHERE code='client.view');
INSERT INTO operations(code,name,category)
SELECT 'transaction.view','Просмотр истории операций','transactions'
WHERE NOT EXISTS(SELECT 1 FROM operations WHERE code='transaction.view');
INSERT INTO operations(code,name,category)
SELECT 'card.block','Блокировка карты','cards'
WHERE NOT EXISTS(SELECT 1 FROM operations WHERE code='card.block');
INSERT INTO operations(code,name,category)
SELECT 'transaction.create','Создание денежной операции','transactions'
WHERE NOT EXISTS(SELECT 1 FROM operations WHERE code='transaction.create');
INSERT INTO role_operations(role_id,operation_id,is_allowed)
SELECT r.id,o.id,0 FROM roles r CROSS JOIN operations o
WHERE o.code IN ('client.view','transaction.view','card.block','transaction.create')
AND NOT EXISTS(SELECT 1 FROM role_operations ro WHERE ro.role_id=r.id AND ro.operation_id=o.id);
UPDATE role_operations SET is_allowed=COALESCE((
 SELECT old_ro.is_allowed FROM role_operations old_ro JOIN operations old_op ON old_op.id=old_ro.operation_id
 WHERE old_ro.role_id=role_operations.role_id
 AND old_op.code=CASE (SELECT code FROM roles WHERE id=role_operations.role_id)
 WHEN 'client' THEN 'client.view_own' WHEN 'employee' THEN 'client.view_any' ELSE '' END
),0)
WHERE operation_id=(SELECT id FROM operations WHERE code='client.view');
UPDATE role_operations SET is_allowed=COALESCE((
 SELECT old_ro.is_allowed FROM role_operations old_ro JOIN operations old_op ON old_op.id=old_ro.operation_id
 WHERE old_ro.role_id=role_operations.role_id
 AND old_op.code=CASE (SELECT code FROM roles WHERE id=role_operations.role_id)
 WHEN 'client' THEN 'transaction.view_own' WHEN 'employee' THEN 'transaction.view_all' ELSE '' END
),0)
WHERE operation_id=(SELECT id FROM operations WHERE code='transaction.view');
UPDATE role_operations SET is_allowed=CASE
 WHEN (SELECT code FROM roles WHERE id=role_id)='client' THEN 1
 WHEN (SELECT code FROM roles WHERE id=role_id)='employee' THEN COALESCE((
  SELECT old_ro.is_allowed FROM role_operations old_ro JOIN operations old_op ON old_op.id=old_ro.operation_id
  WHERE old_ro.role_id=role_operations.role_id AND old_op.code='card.block_any'
 ),0)
 ELSE 0 END
WHERE operation_id=(SELECT id FROM operations WHERE code='card.block');
UPDATE role_operations SET is_allowed=CASE
 WHEN (SELECT code FROM roles WHERE id=role_id) IN ('client','employee')
 AND EXISTS(
  SELECT 1 FROM role_operations x JOIN operations o ON o.id=x.operation_id
  WHERE x.role_id=role_operations.role_id AND x.is_allowed=1
  AND o.code IN ('transaction.deposit','transaction.withdraw','transaction.transfer_own','transaction.transfer_internal','transaction.external_card','transaction.external_details')
 ) THEN 1 ELSE 0 END
WHERE operation_id=(SELECT id FROM operations WHERE code='transaction.create');
UPDATE role_operations SET is_allowed=1
WHERE role_id=(SELECT id FROM roles WHERE code='client')
AND operation_id IN (SELECT id FROM operations WHERE code IN ('account.open','card.issue','card.close'));
UPDATE role_operations SET is_allowed=0
WHERE role_id=(SELECT id FROM roles WHERE code='admin')
AND operation_id IN (SELECT id FROM operations WHERE category IN ('accounts','cards','transactions','clients'));
UPDATE operations SET is_active=0
WHERE code IN ('client.view_own','client.view_any','transaction.view_own','transaction.view_all','card.block_own','card.block_any');
CREATE TABLE cards_new(
 id INTEGER PRIMARY KEY,
 account_id INTEGER NOT NULL REFERENCES accounts(id),
 card_number TEXT NOT NULL UNIQUE,
 expires_at TEXT NOT NULL,
 status TEXT NOT NULL CHECK(status IN ('active','blocked','closed')),
 block_reason TEXT,
 block_description TEXT,
 blocked_by_user_id INTEGER REFERENCES users(id)
);
INSERT INTO cards_new(id,account_id,card_number,expires_at,status,block_reason,block_description,blocked_by_user_id)
SELECT id,account_id,card_number,expires_at,status,block_reason,block_description,blocked_by_user_id FROM cards;
DROP TABLE cards;
ALTER TABLE cards_new RENAME TO cards;
CREATE INDEX idx_cards_account_id ON cards(account_id);
INSERT INTO schema_version(version) VALUES(4);
)SQL");
}

// Миграция 5: добавляет отдельные разрешения на просмотр счетов и карт для клиентов и сотрудников.
void apply_migration_5(sqlite3* db) {
    execute(db, R"SQL(
INSERT INTO operations(code,name,category)
VALUES('account.view','Просмотр счетов клиента','accounts'),('card.view','Просмотр карт клиента','cards');
INSERT INTO role_operations(role_id,operation_id,is_allowed)
SELECT r.id,o.id,CASE WHEN r.code IN ('client','employee') THEN 1 ELSE 0 END
FROM roles r CROSS JOIN operations o
WHERE o.code IN ('account.view','card.view');
INSERT INTO schema_version(version) VALUES(5);
)SQL");
}

// Применяет INI к существующей БД: лимиты типов счетов, матрицу операций и первого администратора.
void synchronize_configuration(sqlite3* db, const Config& config) {
    sqlite3_stmt* policy = nullptr;
    const char* policy_sql = "UPDATE account_types SET allow_negative_balance=?,max_operation_amount_kopecks=?,daily_withdrawal_limit_kopecks=?,daily_transfer_limit_kopecks=? WHERE code=?";
    if (sqlite3_prepare_v2(db, policy_sql, -1, &policy, nullptr) != SQLITE_OK)
        throw std::runtime_error("Ошибка подготовки лимитов типов счетов");
    for (const auto& [code, value] : config.account_policies) {
        sqlite3_reset(policy);
        sqlite3_clear_bindings(policy);
        sqlite3_bind_int(policy, 1, value.allow_negative_balance ? 1 : 0);
        sqlite3_bind_int64(policy, 2, value.max_operation_rub * 100);
        sqlite3_bind_int64(policy, 3, value.daily_withdrawal_rub * 100);
        sqlite3_bind_int64(policy, 4, value.daily_transfer_rub * 100);
        sqlite3_bind_text(policy, 5, code.c_str(), -1, SQLITE_TRANSIENT);
        if (sqlite3_step(policy) != SQLITE_DONE) {
            sqlite3_finalize(policy);
            throw std::runtime_error("Не удалось применить лимиты типа счёта");
        }
        if (sqlite3_changes(db) == 0) {
            sqlite3_finalize(policy);
            throw std::runtime_error("Тип счёта отсутствует в базе данных: " + code);
        }
    }
    sqlite3_finalize(policy);

    execute(db, "DELETE FROM account_type_operations;");
    sqlite3_stmt* type_operation = nullptr;
    const char* type_operation_sql = "INSERT INTO account_type_operations(account_type_id,operation_id) SELECT a.id,o.id FROM account_types a JOIN operations o ON a.code=? AND o.code=?";
    if (sqlite3_prepare_v2(db, type_operation_sql, -1, &type_operation, nullptr) != SQLITE_OK)
        throw std::runtime_error("Ошибка подготовки матрицы операций типов счетов");
    for (const auto& [code, value] : config.account_policies) {
        for (const auto& operation : value.allowed_operations) {
            sqlite3_reset(type_operation);
            sqlite3_clear_bindings(type_operation);
            const std::string operation_code = "transaction." + operation;
            sqlite3_bind_text(type_operation, 1, code.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(type_operation, 2, operation_code.c_str(), -1, SQLITE_TRANSIENT);
            if (sqlite3_step(type_operation) != SQLITE_DONE) {
                sqlite3_finalize(type_operation);
                throw std::runtime_error("Не удалось применить разрешённые операции типа счёта");
            }
            if (sqlite3_changes(db) == 0) {
                sqlite3_finalize(type_operation);
                throw std::runtime_error("Неизвестная операция в account." + code + ": " + operation);
            }
        }
    }
    sqlite3_finalize(type_operation);

    sqlite3_stmt* find_admin = nullptr;
    if (sqlite3_prepare_v2(db, "SELECT id FROM users WHERE login=?", -1, &find_admin, nullptr) != SQLITE_OK)
        throw std::runtime_error("Ошибка проверки первого администратора");
    sqlite3_bind_text(find_admin, 1, config.admin_login.c_str(), -1, SQLITE_TRANSIENT);
    const bool admin_exists = sqlite3_step(find_admin) == SQLITE_ROW;
    sqlite3_finalize(find_admin);

    if (!admin_exists) {
        const auto password_hash = hash_password(config.admin_password);
        sqlite3_stmt* create_admin = nullptr;
        const char* create_sql = "INSERT INTO users(role_id,login,password_hash) SELECT id,?,? FROM roles WHERE code='admin'";
        if (sqlite3_prepare_v2(db, create_sql, -1, &create_admin, nullptr) != SQLITE_OK)
            throw std::runtime_error("Ошибка подготовки создания первого администратора");
        sqlite3_bind_text(create_admin, 1, config.admin_login.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(create_admin, 2, password_hash.c_str(), -1, SQLITE_TRANSIENT);
        if (sqlite3_step(create_admin) != SQLITE_DONE) {
            sqlite3_finalize(create_admin);
            throw std::runtime_error("Не удалось создать первого администратора");
        }
        sqlite3_finalize(create_admin);
    }
}
}

// Открывает БД в выбранном режиме и гарантированно закрывает соединение даже при ошибке чтения.
int read_database_version(const Config& config, bool read_only) {
    sqlite3* db = nullptr;
    const int flags = read_only ? SQLITE_OPEN_READONLY | SQLITE_OPEN_FULLMUTEX : SQLITE_OPEN_READWRITE | SQLITE_OPEN_FULLMUTEX;
    if (sqlite3_open_v2(config.database_path.c_str(), &db, flags, nullptr) != SQLITE_OK) {
        const std::string message = db ? sqlite3_errmsg(db) : "Не удалось открыть базу данных";
        if (db) sqlite3_close(db);
        throw std::runtime_error(message);
    }
    sqlite3_busy_timeout(db, 5000);
    try {
        const int version = version_from_open_database(db);
        sqlite3_close(db);
        return version;
    } catch (...) {
        sqlite3_close(db);
        throw;
    }
}

// Оркестратор миграций: проверяет исходную схему, применяет версии по порядку и фиксирует каждую транзакционно.
void run_database_migrations(const Config& config) {
    const std::filesystem::path path(config.database_path);
    if (path.has_parent_path()) std::filesystem::create_directories(path.parent_path());

    sqlite3* db = nullptr;
    if (sqlite3_open_v2(config.database_path.c_str(), &db, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX, nullptr) != SQLITE_OK) {
        const std::string message = db ? sqlite3_errmsg(db) : "Не удалось открыть базу данных SQLite";
        if (db) sqlite3_close(db);
        throw std::runtime_error(message);
    }

    try {
        sqlite3_busy_timeout(db, 5000);
        execute(db, "PRAGMA journal_mode=WAL;");
        execute(db, "PRAGMA foreign_keys=ON;");

        int version = version_from_open_database(db);
        // Запрещаем старому мигратору менять базу, созданную более новой версией приложения.
        if (version > EXPECTED_DATABASE_VERSION)
            throw std::runtime_error("База данных новее этой версии мигратора.");

        // При отсутствии версии разрешаем инициализацию только действительно пустой базы.
        if (version == 0) {
            sqlite3_stmt* count = nullptr;
            if (sqlite3_prepare_v2(db, "SELECT COUNT(*) FROM sqlite_master WHERE type='table' AND name NOT LIKE 'sqlite_%'", -1, &count, nullptr) != SQLITE_OK)
                throw std::runtime_error("Не удалось проверить пустоту базы данных");
            const bool has_existing_tables = sqlite3_step(count) == SQLITE_ROW && sqlite3_column_int(count, 0) > 0;
            sqlite3_finalize(count);
            // Защита от автоматического принятия неизвестной существующей схемы за новую базу.
            if (has_existing_tables)
                throw std::runtime_error("В базе есть таблицы, но отсутствует schema_version. Автоматическая миграция остановлена во избежание повреждения данных.");

            execute(db, "BEGIN IMMEDIATE;");
            try {
                // Создаёт полный исходный набор таблиц и начальные роли/операции в рамках одной транзакции.
                create_initial_schema(db);
                execute(db, "COMMIT;");
            } catch (...) {
                sqlite3_exec(db, "ROLLBACK;", nullptr, nullptr, nullptr);
                throw;
            }
            version = 1;
        }

        // Применяет обновление схемы 1 → 2 только при точном совпадении текущей версии.
        if (version == 1) {
            execute(db, "BEGIN IMMEDIATE;");
            try {
                execute(db, "INSERT INTO schema_version(version) VALUES(2);");
                execute(db, "COMMIT;");
            } catch (...) {
                sqlite3_exec(db, "ROLLBACK;", nullptr, nullptr, nullptr);
                throw;
            }
            version = 2;
        }

        // Применяет обновление схемы 2 → 3 только после успешного завершения предыдущего этапа.
        if (version == 2) {
            execute(db, "BEGIN IMMEDIATE;");
            try {
                apply_migration_3(db);
                execute(db, "COMMIT;");
            } catch (...) {
                sqlite3_exec(db, "ROLLBACK;", nullptr, nullptr, nullptr);
                throw;
            }
            version = 3;
        }

        // Применяет обновление схемы 3 → 4 с изменениями прав и статусов банковских сущностей.
        if (version == 3) {
            execute(db, "BEGIN IMMEDIATE;");
            try {
                apply_migration_4(db);
                execute(db, "COMMIT;");
            } catch (...) {
                sqlite3_exec(db, "ROLLBACK;", nullptr, nullptr, nullptr);
                throw;
            }
            version = 4;
        }

        // Применяет обновление схемы 4 → 5 с правами просмотра счетов и карт.
        if (version == 4) {
            execute(db, "BEGIN IMMEDIATE;");
            try {
                apply_migration_5(db);
                execute(db, "COMMIT;");
            } catch (...) {
                sqlite3_exec(db, "ROLLBACK;", nullptr, nullptr, nullptr);
                throw;
            }
            version = 5;
        }

        // Проверяет, что последовательность миграций действительно привела к поддерживаемой версии.
        if (version != EXPECTED_DATABASE_VERSION)
            throw std::runtime_error("Не удалось привести базу данных к ожидаемой версии.");

        execute(db, "BEGIN IMMEDIATE;");
        try {
            // Повторно применяет действующие политики из INI в транзакции после обновления структуры.
            synchronize_configuration(db, config);
            execute(db, "COMMIT;");
        } catch (...) {
            sqlite3_exec(db, "ROLLBACK;", nullptr, nullptr, nullptr);
            throw;
        }

        sqlite3_close(db);
    } catch (...) {
        sqlite3_close(db);
        throw;
    }
}
