#include "database.hpp"
#include "auth.hpp"
#include <filesystem>
#include <stdexcept>

namespace {
void execute(sqlite3* db, const char* sql) {
    char* error = nullptr;
    if (sqlite3_exec(db, sql, nullptr, nullptr, &error) != SQLITE_OK) {
        std::string message = error ? error : "SQLite error";
        sqlite3_free(error);
        throw std::runtime_error(message);
    }
}
}

Database::Database(const Config& config) {
    const std::filesystem::path path(config.database_path);
    if (path.has_parent_path()) std::filesystem::create_directories(path.parent_path());
    if (sqlite3_open_v2(config.database_path.c_str(), &db_, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX, nullptr) != SQLITE_OK)
        throw std::runtime_error("Не удалось открыть базу данных SQLite");
    sqlite3_busy_timeout(db_, 5000);
    execute(db_, "PRAGMA journal_mode=WAL;");
    execute(db_, "PRAGMA foreign_keys=ON;");
    initialize(config);
}

Database::~Database() { if (db_) sqlite3_close(db_); }

void Database::initialize(const Config& config) {
    execute(db_, R"SQL(
CREATE TABLE IF NOT EXISTS roles(id INTEGER PRIMARY KEY, code TEXT NOT NULL UNIQUE, name TEXT NOT NULL, description TEXT);
CREATE TABLE IF NOT EXISTS users(id INTEGER PRIMARY KEY, role_id INTEGER NOT NULL REFERENCES roles(id), login TEXT NOT NULL UNIQUE, password_hash TEXT NOT NULL, status TEXT NOT NULL CHECK(status IN ('active','blocked')) DEFAULT 'active', failed_login_attempts INTEGER NOT NULL DEFAULT 0, must_change_password INTEGER NOT NULL DEFAULT 0, created_at TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP);
CREATE TABLE IF NOT EXISTS clients(id INTEGER PRIMARY KEY, user_id INTEGER NOT NULL UNIQUE REFERENCES users(id), full_name TEXT NOT NULL, birth_date TEXT NOT NULL, phone TEXT NOT NULL, email TEXT NOT NULL);
CREATE TABLE IF NOT EXISTS operations(id INTEGER PRIMARY KEY, code TEXT NOT NULL UNIQUE, name TEXT NOT NULL, category TEXT NOT NULL, description TEXT, is_active INTEGER NOT NULL DEFAULT 1);
CREATE TABLE IF NOT EXISTS role_operations(id INTEGER PRIMARY KEY, role_id INTEGER NOT NULL REFERENCES roles(id), operation_id INTEGER NOT NULL REFERENCES operations(id), is_allowed INTEGER NOT NULL CHECK(is_allowed IN (0,1)), UNIQUE(role_id,operation_id));
CREATE TABLE IF NOT EXISTS account_types(id INTEGER PRIMARY KEY, code TEXT NOT NULL UNIQUE, name TEXT NOT NULL, allow_negative_balance INTEGER NOT NULL CHECK(allow_negative_balance IN (0,1)), max_operation_amount_kopecks INTEGER, daily_withdrawal_limit_kopecks INTEGER, daily_transfer_limit_kopecks INTEGER);
CREATE TABLE IF NOT EXISTS account_type_operations(id INTEGER PRIMARY KEY, account_type_id INTEGER NOT NULL REFERENCES account_types(id), operation_id INTEGER NOT NULL REFERENCES operations(id), UNIQUE(account_type_id,operation_id));
CREATE TABLE IF NOT EXISTS accounts(id INTEGER PRIMARY KEY, client_id INTEGER NOT NULL REFERENCES clients(id), account_type_id INTEGER NOT NULL REFERENCES account_types(id), account_number TEXT NOT NULL UNIQUE, balance_kopecks INTEGER NOT NULL DEFAULT 0, currency TEXT NOT NULL DEFAULT 'RUB' CHECK(currency='RUB'), status TEXT NOT NULL CHECK(status IN ('active','blocked','closed')), opened_at TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP, closed_at TEXT);
CREATE TABLE IF NOT EXISTS account_close_requests(id INTEGER PRIMARY KEY, account_id INTEGER NOT NULL REFERENCES accounts(id), client_id INTEGER NOT NULL REFERENCES clients(id), status TEXT NOT NULL CHECK(status IN ('pending','completed','rejected')), created_at TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP, processed_at TEXT, processed_by_user_id INTEGER REFERENCES users(id));
CREATE TABLE IF NOT EXISTS cards(id INTEGER PRIMARY KEY, account_id INTEGER NOT NULL UNIQUE REFERENCES accounts(id), card_number TEXT NOT NULL UNIQUE, expires_at TEXT NOT NULL, status TEXT NOT NULL CHECK(status IN ('active','blocked','closed')), block_reason TEXT, block_description TEXT, blocked_by_user_id INTEGER REFERENCES users(id));
CREATE TABLE IF NOT EXISTS transactions(id INTEGER PRIMARY KEY, type TEXT NOT NULL, amount_kopecks INTEGER NOT NULL CHECK(amount_kopecks > 0), source_account_id INTEGER REFERENCES accounts(id), destination_account_id INTEGER REFERENCES accounts(id), initiator_user_id INTEGER NOT NULL REFERENCES users(id), client_id INTEGER REFERENCES clients(id), reversal_of_id INTEGER REFERENCES transactions(id), recipient_details TEXT, status TEXT NOT NULL CHECK(status IN ('created','completed','rejected','cancelled')), description TEXT, rejection_reason TEXT, created_at TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP, completed_at TEXT);
CREATE TABLE IF NOT EXISTS action_logs(id INTEGER PRIMARY KEY, user_id INTEGER REFERENCES users(id), operation_code TEXT NOT NULL, description TEXT NOT NULL, created_at TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP);
CREATE TABLE IF NOT EXISTS security_logs(id INTEGER PRIMARY KEY, user_id INTEGER REFERENCES users(id), event_type TEXT NOT NULL, description TEXT NOT NULL, created_at TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP);
CREATE TABLE IF NOT EXISTS schema_version(version INTEGER PRIMARY KEY, applied_at TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP);
CREATE INDEX IF NOT EXISTS idx_clients_full_name ON clients(full_name);
CREATE INDEX IF NOT EXISTS idx_clients_phone ON clients(phone);
CREATE INDEX IF NOT EXISTS idx_clients_email ON clients(email);
CREATE INDEX IF NOT EXISTS idx_transactions_client_date ON transactions(client_id,created_at);
CREATE INDEX IF NOT EXISTS idx_transactions_status_date ON transactions(status,created_at);
CREATE UNIQUE INDEX IF NOT EXISTS idx_close_request_pending ON account_close_requests(account_id) WHERE status='pending';
CREATE TRIGGER IF NOT EXISTS transactions_immutable_update BEFORE UPDATE ON transactions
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
CREATE TRIGGER IF NOT EXISTS transactions_immutable_delete BEFORE DELETE ON transactions
BEGIN SELECT RAISE(ABORT,'transaction history cannot be deleted'); END;
CREATE TRIGGER IF NOT EXISTS action_logs_immutable_update BEFORE UPDATE ON action_logs
BEGIN SELECT RAISE(ABORT,'action logs are immutable'); END;
CREATE TRIGGER IF NOT EXISTS action_logs_immutable_delete BEFORE DELETE ON action_logs
BEGIN SELECT RAISE(ABORT,'action logs cannot be deleted'); END;
CREATE TRIGGER IF NOT EXISTS security_logs_immutable_update BEFORE UPDATE ON security_logs
BEGIN SELECT RAISE(ABORT,'security logs are immutable'); END;
CREATE TRIGGER IF NOT EXISTS security_logs_immutable_delete BEFORE DELETE ON security_logs
BEGIN SELECT RAISE(ABORT,'security logs cannot be deleted'); END;
)SQL");
    execute(db_, "INSERT OR IGNORE INTO roles(code,name,description) VALUES('client','Клиент','Клиент банка'),('employee','Сотрудник','Сотрудник банка'),('admin','Администратор','Администратор системы');");
    execute(db_, R"SQL(
INSERT OR IGNORE INTO operations(code,name,category) VALUES
('client.create','Создание клиента','clients'),('account.close_request','Запрос закрытия счёта','accounts'),('client.view_own','Просмотр своей карточки','clients'),('client.view_any','Просмотр карточки клиента','clients'),('client.update','Редактирование клиента','clients'),
('account.open','Открытие счёта','accounts'),('account.close','Закрытие счёта','accounts'),('account.block','Блокировка счёта','accounts'),('account.unblock','Разблокировка счёта','accounts'),
('card.issue','Выпуск карты','cards'),('card.block_own','Блокировка своей карты','cards'),('card.block_any','Блокировка карты клиента','cards'),('card.unblock','Разблокировка карты','cards'),('card.close','Закрытие карты','cards'),
('transaction.deposit','Пополнение','transactions'),('transaction.withdraw','Списание','transactions'),('transaction.transfer_own','Перевод между своими счетами','transactions'),('transaction.transfer_internal','Внутренний перевод','transactions'),('transaction.external_card','Платёж по карте','transactions'),('transaction.external_details','Платёж по реквизитам','transactions'),('transaction.reverse','Обратная операция','transactions'),('transaction.cancel','Отмена созданной операции','transactions'),('transaction.view_own','Просмотр своей истории','transactions'),('transaction.view_all','Просмотр истории всех клиентов','transactions'),
('user.change_password','Смена собственного пароля','users'),('user.password_reset','Сброс пароля пользователя','users'),('user.manage','Управление учётными записями','users'),('user.create_employee','Создание сотрудника','users'),('user.create_admin','Создание администратора','users'),('user.block','Блокировка пользователя','users'),('user.unblock','Разблокировка пользователя','users'),('user.change_role','Изменение роли','users'),('audit.view','Просмотр журнала действий','logs'),('security_log.view','Просмотр журнала безопасности','logs'),('permissions.manage','Управление доступными операциями и правами','users');
INSERT OR IGNORE INTO account_types(code,name,allow_negative_balance,max_operation_amount_kopecks,daily_withdrawal_limit_kopecks,daily_transfer_limit_kopecks) VALUES('current','Текущий',0,50000000,100000000,50000000),('savings','Накопительный',0,30000000,50000000,30000000),('deposit','Депозитный',0,100000000,0,0),('credit','Кредитный',1,30000000,50000000,20000000);
)SQL");
    execute(db_, R"SQL(
INSERT OR IGNORE INTO role_operations(role_id,operation_id,is_allowed)
SELECT r.id,o.id,CASE
WHEN r.code='client' AND o.code IN ('client.view_own','card.block_own','transaction.deposit','transaction.withdraw','transaction.transfer_own','transaction.transfer_internal','transaction.external_card','transaction.external_details','transaction.view_own','account.close_request','user.change_password','transaction.cancel') THEN 1
WHEN r.code='employee' AND o.code IN ('client.create','client.view_any','client.update','account.open','account.close','account.block','account.unblock','card.issue','card.block_any','card.unblock','card.close','transaction.deposit','transaction.withdraw','transaction.transfer_own','transaction.transfer_internal','transaction.external_card','transaction.external_details','transaction.reverse','transaction.cancel','transaction.view_all','user.change_password') THEN 1
WHEN r.code='admin' AND o.code IN ('user.manage','user.password_reset','user.create_employee','user.create_admin','user.block','user.unblock','user.change_role','user.change_password','audit.view','security_log.view','permissions.manage') THEN 1
ELSE 0 END FROM roles r CROSS JOIN operations o;
INSERT OR IGNORE INTO schema_version(version) VALUES(1),(2);
)SQL");
    sqlite3_stmt* migration_stmt = nullptr;
    if (sqlite3_prepare_v2(db_, "SELECT 1 FROM schema_version WHERE version=3", -1, &migration_stmt, nullptr) != SQLITE_OK)
        throw std::runtime_error("Ошибка проверки миграции прав ролей");
    const bool migration_applied = sqlite3_step(migration_stmt) == SQLITE_ROW;
    sqlite3_finalize(migration_stmt);
    if (!migration_applied) {
        execute(db_, R"SQL(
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
INSERT OR IGNORE INTO schema_version(version) VALUES(3);
)SQL");
    }
    sqlite3_stmt* policy_stmt = nullptr;
    if (sqlite3_prepare_v2(db_, "UPDATE account_types SET allow_negative_balance=?,max_operation_amount_kopecks=?,daily_withdrawal_limit_kopecks=?,daily_transfer_limit_kopecks=? WHERE code=?", -1, &policy_stmt, nullptr) != SQLITE_OK) throw std::runtime_error("Ошибка подготовки лимитов типов счетов");
    for (const auto& [code, policy] : config.account_policies) {
        sqlite3_reset(policy_stmt); sqlite3_clear_bindings(policy_stmt);
        sqlite3_bind_int(policy_stmt, 1, policy.allow_negative_balance ? 1 : 0);
        sqlite3_bind_int64(policy_stmt, 2, policy.max_operation_rub * 100);
        sqlite3_bind_int64(policy_stmt, 3, policy.daily_withdrawal_rub * 100);
        sqlite3_bind_int64(policy_stmt, 4, policy.daily_transfer_rub * 100);
        sqlite3_bind_text(policy_stmt, 5, code.c_str(), -1, SQLITE_TRANSIENT);
        if (sqlite3_step(policy_stmt) != SQLITE_DONE) { sqlite3_finalize(policy_stmt); throw std::runtime_error("Не удалось применить лимиты типа счёта"); }
    }
    sqlite3_finalize(policy_stmt);
    execute(db_, "DELETE FROM account_type_operations;");
    sqlite3_stmt* type_op_stmt = nullptr;
    if (sqlite3_prepare_v2(db_, "INSERT INTO account_type_operations(account_type_id,operation_id) SELECT a.id,o.id FROM account_types a JOIN operations o ON a.code=? AND o.code=?", -1, &type_op_stmt, nullptr) != SQLITE_OK) throw std::runtime_error("Ошибка подготовки матрицы операций");
    for (const auto& [code, policy] : config.account_policies) {
        for (const auto& operation : policy.allowed_operations) {
            sqlite3_reset(type_op_stmt); sqlite3_clear_bindings(type_op_stmt);
            const std::string full_code = "transaction." + operation;
            sqlite3_bind_text(type_op_stmt, 1, code.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(type_op_stmt, 2, full_code.c_str(), -1, SQLITE_TRANSIENT);
            if (sqlite3_step(type_op_stmt) != SQLITE_DONE) { sqlite3_finalize(type_op_stmt); throw std::runtime_error("Не удалось применить разрешённые операции типа счёта"); }
            if (sqlite3_changes(db_) == 0) { sqlite3_finalize(type_op_stmt); throw std::runtime_error("Неизвестная операция в account." + code + ": " + operation); }
        }
    }
    sqlite3_finalize(type_op_stmt);
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, "SELECT id FROM users WHERE login=?", -1, &stmt, nullptr) != SQLITE_OK) throw std::runtime_error("Ошибка проверки первого администратора");
    sqlite3_bind_text(stmt, 1, config.admin_login.c_str(), -1, SQLITE_TRANSIENT);
    const bool exists = sqlite3_step(stmt) == SQLITE_ROW;
    sqlite3_finalize(stmt);
    if (!exists) {
        const auto password_hash = hash_password(config.admin_password);
        if (sqlite3_prepare_v2(db_, "INSERT INTO users(role_id,login,password_hash) SELECT id,?,? FROM roles WHERE code='admin'", -1, &stmt, nullptr) != SQLITE_OK) throw std::runtime_error("Ошибка подготовки создания администратора");
        sqlite3_bind_text(stmt, 1, config.admin_login.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(stmt, 2, password_hash.c_str(), -1, SQLITE_TRANSIENT);
        if (sqlite3_step(stmt) != SQLITE_DONE) { sqlite3_finalize(stmt); throw std::runtime_error("Не удалось создать первого администратора"); }
        sqlite3_finalize(stmt);
    }
}
