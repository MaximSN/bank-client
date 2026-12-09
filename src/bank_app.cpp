#include "bank_app.hpp"
#include "auth.hpp"
#include "menu.hpp"
#include <sqlite3.h>
#include <openssl/rand.h>
#include <algorithm>
#include <array>
#include <cctype>
#include <ctime>
#include <cstdint>
#include <iomanip>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <iostream>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>
#include <utility>
#ifdef _WIN32
#include <conio.h>
#else
#include <termios.h>
#include <unistd.h>
#endif

namespace {
struct EndOfInput {};
// Проверяет корректность UTF-8 и запрещает управляющие символы, которые могут ломать ввод и вывод.
bool valid_utf8(const std::string& value) {
    const auto* data = reinterpret_cast<const unsigned char*>(value.data());
    std::size_t i = 0;
    while (i < value.size()) {
        const unsigned char c = data[i];
        if (c <= 0x7F) { if (c < 0x20 || c == 0x7F) return false; ++i; continue; }
        if (c >= 0xC2 && c <= 0xDF) {
            if (i + 1 >= value.size() || (data[i + 1] & 0xC0) != 0x80) return false;
            i += 2; continue;
        }
        if (c >= 0xE0 && c <= 0xEF) {
            if (i + 2 >= value.size()) return false;
            const unsigned char c1 = data[i + 1], c2 = data[i + 2];
            if ((c2 & 0xC0) != 0x80) return false;
            if (c == 0xE0) { if (c1 < 0xA0 || c1 > 0xBF) return false; }
            else if (c == 0xED) { if (c1 < 0x80 || c1 > 0x9F) return false; }
            else if ((c1 & 0xC0) != 0x80) return false;
            i += 3; continue;
        }
        if (c >= 0xF0 && c <= 0xF4) {
            if (i + 3 >= value.size()) return false;
            const unsigned char c1 = data[i + 1];
            if ((data[i + 2] & 0xC0) != 0x80 || (data[i + 3] & 0xC0) != 0x80) return false;
            if (c == 0xF0) { if (c1 < 0x90 || c1 > 0xBF) return false; }
            else if (c == 0xF4) { if (c1 < 0x80 || c1 > 0x8F) return false; }
            else if ((c1 & 0xC0) != 0x80) return false;
            i += 4; continue;
        }
        return false;
    }
    return true;
}
// Нормализует пользовательский ввод, удаляя пробелы и переводы строк по краям.
std::string trim_input(std::string value) {
    const auto first = value.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return {};
    const auto last = value.find_last_not_of(" \t\r\n");
    return value.substr(first, last - first + 1);
}
// RAII-обёртка над sqlite3_stmt: централизует подготовку, привязку параметров и чтение результатов.
struct Stmt {
    sqlite3_stmt* p{};
    Stmt(sqlite3* db, const char* sql) { if (sqlite3_prepare_v2(db, sql, -1, &p, nullptr) != SQLITE_OK) throw std::runtime_error(sqlite3_errmsg(db)); }
    ~Stmt(){ if(p) sqlite3_finalize(p); }
    Stmt(const Stmt&)=delete; Stmt& operator=(const Stmt&)=delete;
    void text(int i,const std::string& v){ if(!valid_utf8(v)) throw std::runtime_error("Текст содержит некорректную последовательность UTF-8."); sqlite3_bind_text(p,i,v.c_str(),-1,SQLITE_TRANSIENT); }
    void integer(int i,long long v){ sqlite3_bind_int64(p,i,v); }
    bool row(){ return sqlite3_step(p)==SQLITE_ROW; }
    void done(){ if(sqlite3_step(p)!=SQLITE_DONE) throw std::runtime_error(sqlite3_errmsg(sqlite3_db_handle(p))); }
    std::string s(int i) const { auto v=sqlite3_column_text(p,i); if(!v)return ""; const auto* value=reinterpret_cast<const char*>(v); const int size=sqlite3_column_bytes(p,i); std::string result(value,static_cast<std::size_t>(size)); return valid_utf8(result)?result:"[некорректный UTF-8]"; }
    long long n(int i) const { return sqlite3_column_int64(p,i); }
};
// Записывает технические ошибки в отдельный файл; сбой самого журнала не прерывает работу приложения.
void log_technical(const std::string& message){try{std::filesystem::create_directories("data");std::ofstream f("data/bank-client-errors.log",std::ios::app);if(f){const auto t=std::time(nullptr);char stamp[32];std::tm tm{};
#ifdef _WIN32
localtime_s(&tm,&t);
#else
localtime_r(&t,&tm);
#endif
std::strftime(stamp,sizeof(stamp),"%Y-%m-%d %H:%M:%S",&tm);f<<stamp<<" ERROR: "<<message<<'\n';}}catch(...) {}}
// Выполняет SQL без выборки строк и передаёт подробность ошибки вызывающему коду.
void exec(sqlite3* db,const char* sql){ char* e=nullptr; if(sqlite3_exec(db,sql,nullptr,nullptr,&e)!=SQLITE_OK){std::string m=e?e:"SQLite error";sqlite3_free(e);throw std::runtime_error(m);} }
// Транзакция с автоматическим откатом: незавершённые изменения не остаются в БД при исключении.
class Transaction {
    sqlite3* db_;
    bool active_{true};
public:
    explicit Transaction(sqlite3* db) : db_(db) { exec(db_,"BEGIN IMMEDIATE"); }
    ~Transaction() { if(active_) sqlite3_exec(db_,"ROLLBACK",nullptr,nullptr,nullptr); }
    Transaction(const Transaction&)=delete;
    Transaction& operator=(const Transaction&)=delete;
    void commit() { exec(db_,"COMMIT"); active_=false; }
};
// Читает обычный ввод, проверяет кодировку и повторяет запрос при некорректном UTF-8.
std::string ask(const std::string& prompt){ for(;;){ std::cout<<prompt; std::string value; if(!std::getline(std::cin,value))throw EndOfInput{}; if(!valid_utf8(value)){std::cout<<"Ввод содержит некорректный UTF-8. Повторите ввод.\n";continue;} return trim_input(std::move(value)); } }
// Читает пароль без отображения символов в терминале; реализация учитывает Windows и POSIX.
std::string ask_secret(const std::string& prompt){for(;;){std::cout<<prompt;std::string value;
#ifdef _WIN32
for(;;){int c=_getch();if(c=='\r'||c=='\n'){std::cout<<'\n';break;}if(c==8){if(!value.empty())value.pop_back();continue;}if(c>=32&&c<=126)value.push_back(static_cast<char>(c));}
#else
termios old_state{},new_state{};bool changed=tcgetattr(STDIN_FILENO,&old_state)==0;if(changed){new_state=old_state;new_state.c_lflag&=static_cast<tcflag_t>(~ECHO);tcsetattr(STDIN_FILENO,TCSAFLUSH,&new_state);}bool received=static_cast<bool>(std::getline(std::cin,value));if(changed){tcsetattr(STDIN_FILENO,TCSAFLUSH,&old_state);std::cout<<'\n';}if(!received)throw EndOfInput{};
#endif
if(!valid_utf8(value)){std::cout<<"Ввод содержит некорректный UTF-8. Повторите ввод.\n";continue;}return value;}}
// Принимает целое число в заданном диапазоне и не пропускает некорректный ввод.
long long number(const std::string& prompt,long long min=0){ for(;;){auto s=ask(prompt); try{std::size_t p=0; auto n=std::stoll(s,&p); if(p==s.size()&&n>=min)return n;}catch(...){} std::cout<<"Введите целое число не меньше "<<min<<".\n";} }
// Очищает терминал перед показом следующего экрана меню или результата операции.
void clear_screen(){std::cout<<"\033[2J\033[H"<<std::flush;}
// Форматирует сумму, хранящуюся в копейках, как рубли с двумя десятичными знаками.
std::string money(long long k){std::ostringstream o;const auto v=k<0?static_cast<std::uint64_t>(-(k+1))+1:static_cast<std::uint64_t>(k);if(k<0)o<<'-';o<<v/100<<','<<std::setw(2)<<std::setfill('0')<<v%100<<" RUB";return o.str();}

// Вычисляет видимую ширину UTF-8-строки с учётом кириллицы и широких символов.
std::size_t display_width(const std::string& value) {
    const auto* s = reinterpret_cast<const unsigned char*>(value.data());
    std::size_t width = 0;
    for (std::size_t i = 0; i < value.size();) {
        std::uint32_t cp = 0;
        std::size_t n = 1;
        if (s[i] < 0x80) cp = s[i];
        else if ((s[i] & 0xE0) == 0xC0 && i + 1 < value.size()) { cp = ((s[i] & 0x1F) << 6) | (s[i+1] & 0x3F); n = 2; }
        else if ((s[i] & 0xF0) == 0xE0 && i + 2 < value.size()) { cp = ((s[i] & 0x0F) << 12) | ((s[i+1] & 0x3F) << 6) | (s[i+2] & 0x3F); n = 3; }
        else if ((s[i] & 0xF8) == 0xF0 && i + 3 < value.size()) { cp = ((s[i] & 0x07) << 18) | ((s[i+1] & 0x3F) << 12) | ((s[i+2] & 0x3F) << 6) | (s[i+3] & 0x3F); n = 4; }
        else { ++width; ++i; continue; }
        const bool combining = (cp >= 0x0300 && cp <= 0x036F) || (cp >= 0x1AB0 && cp <= 0x1AFF) || (cp >= 0x1DC0 && cp <= 0x1DFF) || (cp >= 0x20D0 && cp <= 0x20FF) || (cp >= 0xFE20 && cp <= 0xFE2F);
        const bool wide = (cp >= 0x1100 && cp <= 0x115F) || (cp >= 0x2E80 && cp <= 0xA4CF) || (cp >= 0xAC00 && cp <= 0xD7A3) || (cp >= 0xF900 && cp <= 0xFAFF) || (cp >= 0xFE10 && cp <= 0xFE6F) || (cp >= 0xFF00 && cp <= 0xFF60) || (cp >= 0xFFE0 && cp <= 0xFFE6) || (cp >= 0x1F300 && cp <= 0x1FAFF) || (cp >= 0x20000 && cp <= 0x3FFFD);
        if (!combining) width += wide ? 2 : 1;
        i += n;
    }
    return width;
}
// Рисует моноширинную таблицу с выравниванием по фактической ширине Unicode-символов.
void print_table(const std::vector<std::string>& headers, const std::vector<std::vector<std::string>>& rows) {
    std::vector<std::size_t> widths;
    for (const auto& h : headers) widths.push_back(display_width(h));
    for (const auto& row : rows)
        for (std::size_t i = 0; i < row.size() && i < widths.size(); ++i)
            widths[i] = std::max(widths[i], display_width(row[i]));
    auto print_row = [&](const std::vector<std::string>& row) {
        for (std::size_t i = 0; i < headers.size(); ++i) {
            if (i) std::cout << " | ";
            const std::string value = i < row.size() ? row[i] : "";
            std::cout << value;
            const auto w = display_width(value);
            if (widths[i] > w) std::cout << std::string(widths[i] - w, ' ');
        }
        std::cout << '\n';
    };
    print_row(headers);
    for (std::size_t i = 0; i < headers.size(); ++i) {
        if (i) std::cout << "-+-";
        std::cout << std::string(widths[i], '-');
    }
    std::cout << '\n';
    for (const auto& row : rows) print_row(row);
}
// Получает цифры из криптографического генератора случайных чисел для номеров счетов и карт.
std::string random_digits(int count){std::vector<unsigned char>b(static_cast<size_t>(count));if(RAND_bytes(b.data(),count)!=1)throw std::runtime_error("Генератор случайных чисел недоступен");std::string s;for(auto x:b)s.push_back(static_cast<char>('0'+x%10));return s;}
// Фиксирует бизнес-действие пользователя в журнале аудита.
void log_action(sqlite3* db,int uid,const std::string& code,const std::string& desc){Stmt q(db,"INSERT INTO action_logs(user_id,operation_code,description) VALUES(?,?,?)");q.integer(1,uid);q.text(2,code);q.text(3,desc);q.done();}
// Фиксирует события безопасности, включая события без установленного пользователя.
void log_security(sqlite3* db,int uid,const std::string& code,const std::string& desc){Stmt q(db,"INSERT INTO security_logs(user_id,event_type,description) VALUES(?,?,?)");if(uid)q.integer(1,uid);else sqlite3_bind_null(q.p,1);q.text(2,code);q.text(3,desc);q.done();}
// Проверяет одновременно разрешение роли и активность операции в матрице прав.
bool allowed(sqlite3* db,int role,const std::string& code){Stmt q(db,"SELECT ro.is_allowed FROM role_operations ro JOIN operations o ON o.id=ro.operation_id WHERE ro.role_id=? AND o.code=? AND o.is_active=1");q.integer(1,role);q.text(2,code);return q.row()&&q.n(0)==1;}
// Прерывает действие, если роль пользователя не имеет действующего разрешения.
void require_allowed(sqlite3* db,const UserInfo& u,const std::string& code){if(!allowed(db,u.role_id,code))throw std::runtime_error("Недостаточно прав для этой операции.");}
// Находит внутренний идентификатор роли по её стабильному коду.
int role_id(sqlite3* db,const std::string& code){Stmt q(db,"SELECT id FROM roles WHERE code=?");q.text(1,code);if(!q.row())throw std::runtime_error("Неизвестная роль");return static_cast<int>(q.n(0));}
// Находит клиентскую карточку, связанную с учётной записью вошедшего клиента.
int client_for_user(sqlite3* db,int uid){Stmt q(db,"SELECT id FROM clients WHERE user_id=?");q.integer(1,uid);return q.row()?static_cast<int>(q.n(0)):0;}
// Снимок данных счёта и применимых к нему бизнес-лимитов для проверок операций.
struct Account{int id{},client{};std::string number,type,status;long long balance{};int allow_negative{};long long max_op{},daily_withdraw{},daily_transfer{};};
// Загружает счёт вместе с типом, статусом, балансом и ограничениями типа счёта.
Account get_account(sqlite3* db,const std::string& num){Stmt q(db,"SELECT a.id,a.client_id,a.account_number,a.balance_kopecks,a.status,t.code,t.allow_negative_balance,COALESCE(t.max_operation_amount_kopecks,0),COALESCE(t.daily_withdrawal_limit_kopecks,0),COALESCE(t.daily_transfer_limit_kopecks,0) FROM accounts a JOIN account_types t ON t.id=a.account_type_id WHERE a.account_number=? AND t.code='current'");q.text(1,num);if(!q.row())throw std::runtime_error("Счёт не найден.");return{static_cast<int>(q.n(0)),static_cast<int>(q.n(1)),q.s(2),q.s(5),q.s(4),q.n(3),static_cast<int>(q.n(6)),q.n(7),q.n(8),q.n(9)};}

// Показывает доступные счета и возвращает выбранный номер с учётом владельца и статуса.
std::string select_account_number(sqlite3* db,int cid,const std::string& prompt,bool active_only=false,bool closable_only=false){
    std::string sql="SELECT a.account_number,t.name,a.balance_kopecks,a.status,c.full_name FROM accounts a JOIN account_types t ON t.id=a.account_type_id JOIN clients c ON c.id=a.client_id WHERE t.code='current'";
    if(cid)sql+=" AND a.client_id=?";
    if(active_only)sql+=" AND a.status='active'";
    if(closable_only)sql+=" AND a.status<>'closed' AND NOT EXISTS(SELECT 1 FROM account_close_requests r WHERE r.account_id=a.id AND r.status='pending')";
    sql+=" ORDER BY a.id";
    Stmt q(db,sql.c_str());if(cid)q.integer(1,cid);
    std::vector<std::string> numbers;std::vector<std::vector<std::string>> rows;
    while(q.row()){numbers.push_back(q.s(0));std::vector<std::string> row{std::to_string(numbers.size()),q.s(1),q.s(0),money(q.n(2)),q.s(3)};if(!cid)row.push_back(q.s(4));rows.push_back(std::move(row));}
    if(rows.empty()){std::cout<<"Нет текущих счетов, доступных для выбранного действия.\n";return{};}
    std::cout<<"\n"<<prompt<<"\n";
    auto headers=std::vector<std::string>{"№","Тип","Номер счёта","Баланс","Статус"};if(!cid)headers.push_back("Клиент");
    print_table(headers,rows);
    const auto selected=number("Выберите счёт (0 — назад): ");
    if(selected==0)return{};
    if(selected>numbers.size())throw std::runtime_error("Неверный номер счёта");
    return numbers[static_cast<std::size_t>(selected-1)];
}
// Показывает карты клиента с фильтром по статусу для блокировки, разблокировки или закрытия.
std::string select_card_number(sqlite3* db,int cid,const std::string& status_filter=""){
    std::string sql="SELECT c.card_number,c.status,c.expires_at,t.name,a.account_number FROM cards c JOIN accounts a ON a.id=c.account_id JOIN account_types t ON t.id=a.account_type_id WHERE a.client_id=? AND t.code='current'";
    if(status_filter=="active")sql+=" AND c.status='active'";
    else if(status_filter=="blocked")sql+=" AND c.status='blocked'";
    else if(status_filter=="not_closed")sql+=" AND c.status<>'closed'";
    sql+=" ORDER BY c.id";
    Stmt q(db,sql.c_str());q.integer(1,cid);
    std::vector<std::string> numbers;std::vector<std::vector<std::string>> rows;
    while(q.row()){numbers.push_back(q.s(0));rows.push_back({std::to_string(numbers.size()),q.s(3),q.s(0),q.s(4),q.s(1),q.s(2)});}
    if(rows.empty()){std::cout<<"Нет карт, доступных для выбранного действия.\n";return{};}
    std::cout<<"\nКарты клиента\n";print_table({"№","Тип счёта","Номер карты","Счёт","Статус","Действует до"},rows);
    const auto selected=number("Выберите карту (0 — назад): ");
    if(selected==0)return{};
    if(selected>numbers.size())throw std::runtime_error("Неверный номер карты в списке");
    return numbers[static_cast<std::size_t>(selected-1)];
}
// Выводит все счета выбранного клиента, включая баланс, статус и даты жизненного цикла.
void show_accounts(sqlite3* db,int cid){
    Stmt q(db,"SELECT t.name,a.account_number,a.balance_kopecks,a.status,a.opened_at,COALESCE(a.closed_at,'') FROM accounts a JOIN account_types t ON t.id=a.account_type_id WHERE a.client_id=? AND t.code='current' ORDER BY a.id");
    q.integer(1,cid);
    std::vector<std::vector<std::string>> rows;
    while(q.row())rows.push_back({std::to_string(rows.size()+1),q.s(0),q.s(1),money(q.n(2)),q.s(3),q.s(4),q.s(5)});
    std::cout<<"\nСчета клиента\n";
    if(rows.empty())std::cout<<"У клиента пока нет счетов.\n";
    else print_table({"№","Тип","Номер счёта","Баланс","Статус","Открыт","Закрыт"},rows);
}
// Выводит все карты клиента и сведения о привязанном счёте и сроке действия.
void show_cards(sqlite3* db,int cid){
    Stmt q(db,"SELECT c.card_number,t.name,a.account_number,c.status,c.expires_at FROM cards c JOIN accounts a ON a.id=c.account_id JOIN account_types t ON t.id=a.account_type_id WHERE a.client_id=? AND t.code='current' ORDER BY c.id");
    q.integer(1,cid);
    std::vector<std::vector<std::string>> rows;
    while(q.row())rows.push_back({std::to_string(rows.size()+1),q.s(0),q.s(1),q.s(2),q.s(3),q.s(4)});
    std::cout<<"\nКарты клиента\n";
    if(rows.empty())std::cout<<"У клиента пока нет карт.\n";
    else print_table({"№","Номер карты","Тип счёта","Счёт","Статус","Действует до"},rows);
}
// Преобразует бизнес-код типа счёта во внутренний идентификатор БД.
int account_type_id(sqlite3* db,const std::string& code){Stmt q(db,"SELECT id FROM account_types WHERE code=?");q.text(1,code);if(!q.row())throw std::runtime_error("Неизвестный тип счёта");return static_cast<int>(q.n(0));}
// Возвращает русское название типа счёта для пользовательского интерфейса.
std::string account_type_name(const std::string& c){if(c=="current")return"Текущий";if(c=="savings")return"Накопительный";if(c=="deposit")return"Депозитный";return"Кредитный";}
// Кратко отображает счета клиента в карточке клиента и связанных сценариях.
void print_accounts(sqlite3* db,int cid){Stmt q(db,"SELECT a.account_number,t.name,a.balance_kopecks,a.status FROM accounts a JOIN account_types t ON t.id=a.account_type_id WHERE a.client_id=? AND t.code='current' ORDER BY a.id");q.integer(1,cid);std::vector<std::vector<std::string>> rows;while(q.row())rows.push_back({q.s(0),q.s(1),money(q.n(2)),q.s(3)});std::cout<<"\nСчета клиента:\n";if(rows.empty())std::cout<<"Нет счетов.\n";else print_table({"Номер счёта","Тип","Баланс","Статус"},rows);}
// Показывает карточку клиента вместе с состоянием его учётной записи.
void show_client(sqlite3* db,int cid){Stmt q(db,"SELECT c.full_name,c.birth_date,c.phone,c.email,u.login,u.status,u.created_at FROM clients c JOIN users u ON u.id=c.user_id WHERE c.id=?");q.integer(1,cid);if(!q.row())throw std::runtime_error("Карточка клиента не найдена");std::cout<<"\nФИО: "<<q.s(0)<<"\nДата рождения: "<<q.s(1)<<"\nТелефон: "<<q.s(2)<<"\nEmail: "<<q.s(3)<<"\nЛогин: "<<q.s(4)<<"\nСтатус учётной записи: "<<q.s(5)<<"\nСоздана: "<<q.s(6)<<"\n";print_accounts(db,cid);Stmt cards(db,"SELECT c.card_number,c.status,c.expires_at,COALESCE(c.block_reason,''),COALESCE(c.block_description,''),COALESCE(u.login,'') FROM cards c JOIN accounts a ON a.id=c.account_id JOIN account_types t ON t.id=a.account_type_id LEFT JOIN users u ON u.id=c.blocked_by_user_id WHERE a.client_id=? AND t.code='current' ORDER BY c.id");cards.integer(1,cid);std::vector<std::vector<std::string>> card_rows;while(cards.row())card_rows.push_back({cards.s(0),cards.s(1),cards.s(2),cards.s(4),cards.s(5)});std::cout<<"\nКарты клиента:\n";if(card_rows.empty())std::cout<<"Нет карт.\n";else print_table({"Номер карты","Статус","Действует до","Причина блокировки","Инициатор"},card_rows);}
// Проверяет минимальные требования к паролю: длину, верхний и нижний регистр, цифру и спецсимвол.
bool strong_password(const std::string& p){return p.size()>=8&&std::any_of(p.begin(),p.end(),[](unsigned char c){return std::isupper(c);})&&std::any_of(p.begin(),p.end(),[](unsigned char c){return std::islower(c);})&&std::any_of(p.begin(),p.end(),[](unsigned char c){return std::isdigit(c);})&&std::any_of(p.begin(),p.end(),[](unsigned char c){return !std::isalnum(c);});}
// Создаёт учётную запись с хешем пароля и назначенной ролью; временный пароль может требовать смены.
void create_user(sqlite3* db,const UserInfo& actor,const std::string& role,const std::string& login,const std::string& pass,bool force_change=false){if(login.empty()||!strong_password(pass))throw std::runtime_error("Логин обязателен; пароль должен содержать минимум 8 символов, верхний и нижний регистр, цифру и спецсимвол.");Stmt q(db,"INSERT INTO users(role_id,login,password_hash,must_change_password) VALUES(?,?,?,?)");q.integer(1,role_id(db,role));q.text(2,login);auto h=hash_password(pass);q.text(3,h);q.integer(4,force_change?1:0);q.done();log_action(db,actor.id,"user.create","Создана учётная запись роли "+role+", логин "+login);}
// Регистрирует клиента и его карточку, связывая персональные данные с отдельной учётной записью.
void create_client(sqlite3* db,const UserInfo& actor){require_allowed(db,actor,"client.create");auto login=ask("Логин клиента (номер квартиры/идентификатор): ");auto pass=ask_secret("Временный пароль (минимум 8 символов): ");auto name=ask("ФИО: ");auto birth=ask("Дата рождения (ГГГГ-ММ-ДД): ");auto phone=ask("Телефон: ");auto email=ask("Email: ");exec(db,"BEGIN IMMEDIATE");try{create_user(db,actor,"client",login,pass,true);Stmt q(db,"INSERT INTO clients(user_id,full_name,birth_date,phone,email) SELECT id,?,?,?,? FROM users WHERE login=?");q.text(1,name);q.text(2,birth);q.text(3,phone);q.text(4,email);q.text(5,login);q.done();exec(db,"COMMIT");std::cout<<"Клиент создан. При первом входе потребуется сменить пароль.\n";}catch(...){exec(db,"ROLLBACK");throw;}}
// Позволяет сотруднику найти клиента, для которого будет выполнено действие.
int find_client(sqlite3* db,const UserInfo& u){
    require_allowed(db,u,"client.view");
    auto load=[&](const std::string& term,bool limited,std::vector<int>& ids,std::vector<std::vector<std::string>>& rows){
        std::string sql="SELECT c.id,u.login,c.full_name,c.phone,c.email FROM clients c JOIN users u ON u.id=c.user_id JOIN roles r ON r.id=u.role_id WHERE r.code='client'";
        if(!term.empty())sql+=" AND (c.full_name LIKE '%'||?||'%' OR c.phone LIKE '%'||?||'%' OR c.email LIKE '%'||?||'%' OR u.login LIKE '%'||?||'%' OR EXISTS(SELECT 1 FROM accounts a JOIN account_types at ON at.id=a.account_type_id WHERE a.client_id=c.id AND at.code='current' AND a.account_number LIKE '%'||?||'%') OR EXISTS(SELECT 1 FROM cards ca JOIN accounts aa ON aa.id=ca.account_id JOIN account_types at ON at.id=aa.account_type_id WHERE aa.client_id=c.id AND at.code='current' AND ca.card_number LIKE '%'||?||'%'))";
        sql+=" ORDER BY c.id DESC";
        if(limited)sql+=" LIMIT 20";
        Stmt q(db,sql.c_str());
        if(!term.empty())for(int i=1;i<=6;++i)q.text(i,term);
        while(q.row()){
            ids.push_back(static_cast<int>(q.n(0)));
            rows.push_back({std::to_string(ids.size()),std::to_string(q.n(0)),q.s(1),q.s(2),q.s(3),q.s(4)});
        }
    };
    std::vector<int> ids;
    std::vector<std::vector<std::string>> rows;
    load("",true,ids,rows);
    if(rows.empty()){std::cout<<"Клиенты не найдены.\n";return 0;}
    print_table({"№","ID","Логин","ФИО","Телефон","Email"},rows);
    std::cout<<"\n"<<ids.size()+1<<" — Найти\n0 — Назад\n";
    auto selected=number("Выбор: ");
    if(selected==0)return 0;
    if(selected==ids.size()+1){
        const auto term=ask("Поиск по ФИО, телефону, email, логину, номеру счёта или карты: ");
        ids.clear();rows.clear();
        load(term,false,ids,rows);
        if(rows.empty()){std::cout<<"Ничего не найдено.\n";return 0;}
        print_table({"№","ID","Логин","ФИО","Телефон","Email"},rows);
        selected=number("Номер клиента (0 — назад): ");
    }
    if(selected==0||selected>ids.size())return 0;
    return ids[static_cast<std::size_t>(selected-1)];
}
// Изменяет контактные и анкетные данные выбранного клиента с проверкой прав.
void edit_client(sqlite3* db,const UserInfo& u,int cid){require_allowed(db,u,"client.update");Stmt q(db,"SELECT full_name,birth_date,phone,email FROM clients WHERE id=?");q.integer(1,cid);if(!q.row())throw std::runtime_error("Клиент не найден");auto name=ask("ФИО ["+q.s(0)+"]: ");auto birth=ask("Дата рождения ["+q.s(1)+"]: ");auto phone=ask("Телефон ["+q.s(2)+"]: ");auto email=ask("Email ["+q.s(3)+"]: ");Stmt u1(db,"UPDATE clients SET full_name=?,birth_date=?,phone=?,email=? WHERE id=?");u1.text(1,name.empty()?q.s(0):name);u1.text(2,birth.empty()?q.s(1):birth);u1.text(3,phone.empty()?q.s(2):phone);u1.text(4,email.empty()?q.s(3):email);u1.integer(5,cid);u1.done();log_action(db,u.id,"client.update","Изменена карточка клиента ID "+std::to_string(cid));}
// Открывает клиенту счёт выбранного банковского типа и записывает событие аудита.
void open_account(sqlite3* db,const UserInfo& u,int cid){
    if(u.role_code!="client"&&u.role_code!="employee")throw std::runtime_error("Открытие счёта доступно клиенту и сотруднику");
    require_allowed(db,u,"account.open");
    const std::string type="current";
    const auto num="40817"+random_digits(15);
    Transaction tx(db);
    require_allowed(db,u,"account.open");
    Stmt client(db,"SELECT 1 FROM clients WHERE id=?");client.integer(1,cid);
    if(!client.row())throw std::runtime_error("Клиент не найден");
    Stmt q(db,"INSERT INTO accounts(client_id,account_type_id,account_number,balance_kopecks,status) VALUES(?,?,?,0,'active')");
    q.integer(1,cid);q.integer(2,account_type_id(db,type));q.text(3,num);q.done();
    const auto account_id=sqlite3_last_insert_rowid(db);
    log_action(db,u.id,"account.open","Открыт текущий счёт ID "+std::to_string(account_id));
    tx.commit();
    std::cout<<"Открыт текущий счёт "<<num<<std::endl;
}
// Выпускает карту только к активному счёту того же клиента; карта получает срок действия три года.
void issue_card(sqlite3* db,const UserInfo& u,int cid){
    if(u.role_code!="client"&&u.role_code!="employee")throw std::runtime_error("Выпуск карт доступен клиенту и сотруднику");
    require_allowed(db,u,"card.issue");
    auto num=select_account_number(db,cid,"Счета клиента для выпуска карты",true);if(num.empty())return;
    auto card="4"+random_digits(15);
    Transaction tx(db);
    require_allowed(db,u,"card.issue");
    auto a=get_account(db,num);
    if(a.client!=cid)throw std::runtime_error("Счёт принадлежит другому клиенту");
    // К заблокированному или закрытому счёту нельзя выпускать новую карту.
    if(a.status!="active")throw std::runtime_error("Карта может быть выпущена только к активному счёту");
    Stmt q(db,"INSERT INTO cards(account_id,card_number,expires_at,status) VALUES(?,?,date('now','+3 years'),'active')");
    q.integer(1,a.id);q.text(2,card);q.done();
    log_action(db,u.id,"card.issue","Выпущена карта для счёта ID "+std::to_string(a.id));
    tx.commit();
    std::cout<<"Карта выпущена: "<<card<<" (тестовый номер)\n";
}
// Сотрудник блокирует или разблокирует счёт; блокировка также блокирует активные связанные карты.
void set_account_status(sqlite3* db,const UserInfo& u,int cid,const std::string& op){
    if(u.role_code!="employee")throw std::runtime_error("Управление статусом счетов выполняет сотрудник");
    if(op=="block")require_allowed(db,u,"account.block");
    else if(op=="unblock")require_allowed(db,u,"account.unblock");
    else throw std::runtime_error("Неизвестное действие со счётом");
    auto num=select_account_number(db,cid,"Счета клиента — изменение статуса",op=="block");if(num.empty())return;
    Transaction tx(db);
    if(op=="block")require_allowed(db,u,"account.block");else require_allowed(db,u,"account.unblock");
    auto a=get_account(db,num);
    // При блокировке счёта связанные активные карты переводятся в blocked с причиной account_block.
    if(op=="block"){
        // К заблокированному или закрытому счёту нельзя выпускать новую карту.
        if(a.status!="active")throw std::runtime_error("Заблокировать можно только активный счёт");
        Stmt q(db,"UPDATE accounts SET status='blocked' WHERE id=? AND status='active'");q.integer(1,a.id);q.done();
        if(sqlite3_changes(db)!=1)throw std::runtime_error("Состояние счёта изменилось; повторите операцию");
        Stmt c(db,"UPDATE cards SET status='blocked',block_reason='account_block',block_description='Блокировка связанного счёта',blocked_by_user_id=? WHERE account_id=? AND status='active'");
        c.integer(1,u.id);c.integer(2,a.id);c.done();
        log_action(db,u.id,"account.block","Заблокирован счёт ID "+std::to_string(a.id));
    // Отказ пользователя от подтверждения переводит созданную операцию в cancelled без движения денег.
    }else{
        if(a.status!="blocked")throw std::runtime_error("Разблокировать можно только заблокированный счёт");
        Stmt q(db,"UPDATE accounts SET status='active' WHERE id=? AND status='blocked'");q.integer(1,a.id);q.done();
        if(sqlite3_changes(db)!=1)throw std::runtime_error("Состояние счёта изменилось; повторите операцию");
        Stmt c(db,"UPDATE cards SET status='active',block_reason=NULL,block_description=NULL,blocked_by_user_id=NULL WHERE account_id=? AND status='blocked' AND block_reason='account_block'");
        c.integer(1,a.id);c.done();
        log_action(db,u.id,"account.unblock","Разблокирован счёт ID "+std::to_string(a.id));
    }
    tx.commit();std::cout<<"Статус счёта обработан.\n";
}
// Управляет жизненным циклом карты; разблокировка запрещена, пока связанному счёту присвоен статус blocked.
void manage_card(sqlite3* db,const UserInfo& u,int cid,const std::string& op){
    if(u.role_code!="client"&&u.role_code!="employee")throw std::runtime_error("Управление картами выполняет клиент или сотрудник");
    if(op=="block")require_allowed(db,u,"card.block");
    else if(op=="unblock")require_allowed(db,u,"card.unblock");
    else if(op=="close")require_allowed(db,u,"card.close");
    else throw std::runtime_error("Неизвестное действие с картой");
    const auto filter=op=="block"?"active":(op=="unblock"?"blocked":"not_closed");
    auto card=select_card_number(db,cid,filter);if(card.empty())return;
    std::string reason="user_request";
    std::string description="Блокировка по инициативе клиента";
    if(op=="block"&&u.role_code!="client"){
        std::cout<<"Причина блокировки: 1 — инициатива сотрудника/администратора, 2 — подозрение на мошенничество, 3 — утеря/кража, 4 — иная причина\n";
        auto choice=number("Причина: ",1);
        if(choice==1){reason="employee_request";description="Блокировка по инициативе сотрудника";}
        else if(choice==2){reason="fraud";description="Подозрение на мошенничество";}
        else if(choice==3){reason="lost_stolen";description="Утеря или кража";}
        else if(choice==4){reason="other";description=ask("Пояснение: ");if(description.empty())throw std::runtime_error("Для иной причины обязательно пояснение");}
        else throw std::runtime_error("Неизвестная причина");
    }
    Transaction tx(db);
    if(op=="block")require_allowed(db,u,"card.block");
    else if(op=="unblock")require_allowed(db,u,"card.unblock");
    else require_allowed(db,u,"card.close");
    Stmt q(db,"SELECT c.id,c.status,a.client_id,a.status FROM cards c JOIN accounts a ON a.id=c.account_id WHERE c.card_number=?");
    q.text(1,card);if(!q.row())throw std::runtime_error("Карта не найдена");
    int id=static_cast<int>(q.n(0));int owner=static_cast<int>(q.n(2));
    auto status=q.s(1);auto account_status=q.s(3);
    if(u.role_code=="client"&&owner!=cid)throw std::runtime_error("Можно управлять только собственной картой");
    // При блокировке счёта связанные активные карты переводятся в blocked с причиной account_block.
    if(op=="block"){
        if(status!="active")throw std::runtime_error("Заблокировать можно только активную карту");
        Stmt x(db,"UPDATE cards SET status='blocked',block_reason=?,block_description=?,blocked_by_user_id=? WHERE id=? AND status='active'");
        x.text(1,reason);x.text(2,description);x.integer(3,u.id);x.integer(4,id);x.done();
    }else if(op=="unblock"){
        // Карта, заблокированная вместе со счётом, не может быть разблокирована отдельно до разблокировки счёта.
        if(account_status=="blocked")throw std::runtime_error("Сначала необходимо разблокировать счёт");
        if(status!="blocked")throw std::runtime_error("Карта не заблокирована");
        Stmt x(db,"UPDATE cards SET status='active',block_reason=NULL,block_description=NULL,blocked_by_user_id=NULL WHERE id=? AND status='blocked'");
        x.integer(1,id);x.done();
    // Отказ пользователя от подтверждения переводит созданную операцию в cancelled без движения денег.
    }else{
        if(status=="closed")throw std::runtime_error("Карта уже закрыта");
        Stmt x(db,"UPDATE cards SET status='closed' WHERE id=? AND status<>'closed'");x.integer(1,id);x.done();
    }
    if(sqlite3_changes(db)!=1)throw std::runtime_error("Состояние карты изменилось; повторите операцию");
    log_action(db,u.id,"card."+op,"Изменён статус карты ID "+std::to_string(id));
    tx.commit();std::cout<<(op=="close"?"Карта закрыта.\n":"Статус карты обновлён.\n");
}
// Позволяет пользователю сменить собственный пароль после проверки текущего пароля.
void change_password(sqlite3* db,const UserInfo& u){require_allowed(db,u,"user.change_password");auto old=ask_secret("Текущий пароль: ");Stmt q(db,"SELECT password_hash FROM users WHERE id=?");q.integer(1,u.id);if(!q.row()||!verify_password(old,q.s(0)))throw std::runtime_error("Неверный текущий пароль");auto p=ask_secret("Новый пароль: ");if(!strong_password(p))throw std::runtime_error("Пароль должен содержать минимум 8 символов, верхний и нижний регистр, цифру и спецсимвол");auto h=hash_password(p);Stmt x(db,"UPDATE users SET password_hash=?,must_change_password=0,failed_login_attempts=0 WHERE id=?");x.text(1,h);x.integer(2,u.id);x.done();log_action(db,u.id,"user.change_password","Пользователь изменил пароль");std::cout<<"Пароль изменён.\n";}
// Администратор задаёт новый временный пароль другому пользователю.
void reset_user_password(sqlite3* db,const UserInfo& u){require_allowed(db,u,"user.password_reset");if(u.role_code!="admin")throw std::runtime_error("Сброс паролей выполняет администратор");auto login=ask("Логин пользователя: ");Stmt q(db,"SELECT id FROM users WHERE login=? AND id<>?");q.text(1,login);q.integer(2,u.id);if(!q.row())throw std::runtime_error("Пользователь не найден или нельзя сбросить собственный пароль");const int target_id=static_cast<int>(q.n(0));auto pass=ask_secret("Новый временный пароль (минимум 8 символов): ");if(!strong_password(pass))throw std::runtime_error("Пароль должен содержать минимум 8 символов, верхний и нижний регистр, цифру и спецсимвол");auto h=hash_password(pass);Stmt x(db,"UPDATE users SET password_hash=?,must_change_password=1,failed_login_attempts=0,status='active' WHERE id=?");x.text(1,h);x.integer(2,target_id);x.done();log_action(db,u.id,"user.password_reset","Сброшен пароль учётной записи "+login);log_security(db,target_id,"password_reset","Пароль сброшен администратором");std::cout<<"Пароль сброшен. При следующем входе пользователь должен задать новый пароль.\n";}
// Клиент подаёт заявку на закрытие своего счёта; фактическое закрытие выполняется после проверки.
void request_account_close(sqlite3* db,const UserInfo& u,int cid){if(u.role_code!="client")throw std::runtime_error("Заявку на закрытие счёта подаёт клиент");require_allowed(db,u,"account.close_request");auto num=select_account_number(db,cid,"Ваши счета — запрос закрытия",false,true);if(num.empty())return;auto a=get_account(db,num);if(a.client!=cid)throw std::runtime_error("Это не ваш счёт");if(a.status=="closed")throw std::runtime_error("Счёт уже закрыт");Stmt pending(db,"SELECT 1 FROM account_close_requests WHERE account_id=? AND status='pending'");pending.integer(1,a.id);if(pending.row())throw std::runtime_error("Для этого счёта уже есть ожидающий запрос");Stmt q(db,"INSERT INTO account_close_requests(account_id,client_id,status) VALUES(?,?,'pending')");q.integer(1,a.id);q.integer(2,cid);q.done();log_action(db,u.id,"account.close_request","Создан запрос на закрытие счёта ID "+std::to_string(sqlite3_last_insert_rowid(db)));std::cout<<"Запрос передан сотруднику. Счёт будет закрыт после проверки нулевого баланса.\n";}
// Сотрудник рассматривает заявки и закрывает счёт только при нулевом балансе.
void process_close_requests(sqlite3* db,const UserInfo& u){
    if(u.role_code!="employee")throw std::runtime_error("Запросы на закрытие счетов обрабатывает сотрудник");
    require_allowed(db,u,"account.close");
    Stmt q(db,"SELECT r.id,a.account_number,a.balance_kopecks,c.full_name FROM account_close_requests r JOIN accounts a ON a.id=r.account_id JOIN account_types t ON t.id=a.account_type_id JOIN clients c ON c.id=r.client_id WHERE r.status='pending' AND t.code='current' ORDER BY r.id");
    std::vector<std::vector<std::string>> rows;while(q.row())rows.push_back({std::to_string(q.n(0)),q.s(1),money(q.n(2)),q.s(3)});if(!rows.empty())print_table({"ID запроса","Счёт","Баланс","Клиент"},rows);
    Stmt count(db,"SELECT COUNT(*) FROM account_close_requests r JOIN accounts a ON a.id=r.account_id JOIN account_types t ON t.id=a.account_type_id WHERE r.status='pending' AND t.code='current'");
    if(!count.row()||count.n(0)==0){
        std::cout<<"Нет ожидающих запросов.\n";
        return;
    }
    auto id=number("ID запроса (0 — отмена): ");
    if(!id)return;
    Transaction tx(db);
    require_allowed(db,u,"account.close");
    Stmt request(db,"SELECT r.account_id FROM account_close_requests r JOIN accounts a ON a.id=r.account_id JOIN account_types t ON t.id=a.account_type_id WHERE r.id=? AND r.status='pending' AND t.code='current'");
    request.integer(1,id);
    if(!request.row())throw std::runtime_error("Запрос уже обработан или не найден");
    int aid=static_cast<int>(request.n(0));
    Stmt account(db,"SELECT a.balance_kopecks FROM accounts a JOIN account_types t ON t.id=a.account_type_id WHERE a.id=? AND a.status<>'closed' AND t.code='current'");
    account.integer(1,aid);
    if(!account.row())throw std::runtime_error("Счёт не найден или уже закрыт");
    // Счёт закрывается только после полного погашения остатка; ненулевой баланс требует предварительных операций.
    if(account.n(0)!=0){
        Stmt reject(db,"UPDATE account_close_requests SET status='rejected',processed_at=CURRENT_TIMESTAMP,processed_by_user_id=? WHERE id=? AND status='pending'");
        reject.integer(1,u.id);
        reject.integer(2,id);
        reject.done();
        if(sqlite3_changes(db)!=1)throw std::runtime_error("Запрос уже обработан; повторите операцию");
        log_action(db,u.id,"account.close_request","Отклонён запрос на закрытие счёта ID "+std::to_string(aid)+" из-за ненулевого баланса");
        tx.commit();
        std::cout<<"Запрос отклонён: баланс счёта не равен нулю.\n";
        return;
    }
    Stmt close(db,"UPDATE accounts SET status='closed',closed_at=CURRENT_TIMESTAMP WHERE id=? AND balance_kopecks=0 AND status<>'closed'");
    close.integer(1,aid);
    close.done();
    if(sqlite3_changes(db)!=1)throw std::runtime_error("Состояние счёта изменилось; запрос не выполнен");
    Stmt card(db,"UPDATE cards SET status='closed' WHERE account_id=? AND status<>'closed'");
    card.integer(1,aid);
    card.done();
    Stmt done(db,"UPDATE account_close_requests SET status='completed',processed_at=CURRENT_TIMESTAMP,processed_by_user_id=? WHERE id=? AND status='pending'");
    done.integer(1,u.id);
    done.integer(2,id);
    done.done();
    if(sqlite3_changes(db)!=1)throw std::runtime_error("Запрос уже обработан; операция отменена");
    log_action(db,u.id,"account.close","Закрыт счёт ID "+std::to_string(aid)+" по запросу клиента");
    tx.commit();
    std::cout<<"Счёт закрыт.\n";
}

// Административное управление учётными записями сотрудников и клиентов.
void user_admin(sqlite3* db,const UserInfo& u){require_allowed(db,u,"user.manage");if(u.role_code!="admin")throw std::runtime_error("Управление учётными записями выполняет администратор");std::cout<<"1 — создать сотрудника\n2 — создать администратора\n3 — блокировать учётную запись\n4 — разблокировать учётную запись\n5 — изменить роль\n6 — сбросить пароль пользователя\n0 — назад\n";auto n=number("Действие: ");if(n==0)return;if(n==6){reset_user_password(db,u);return;}if(n==1||n==2){require_allowed(db,u,n==1?"user.create_employee":"user.create_admin");auto login=ask("Логин: ");auto pass=ask_secret("Пароль: ");if(!strong_password(pass))throw std::runtime_error("Пароль должен содержать минимум 8 символов, верхний и нижний регистр, цифру и спецсимвол");create_user(db,u,n==1?"employee":"admin",login,pass);std::cout<<"Учётная запись создана.\n";return;}if(n!=3&&n!=4&&n!=5)throw std::runtime_error("Неверное действие");auto login=ask("Логин пользователя: ");Stmt q(db,"SELECT id FROM users WHERE login=?");q.text(1,login);if(!q.row())throw std::runtime_error("Пользователь не найден");int id=static_cast<int>(q.n(0));if(id==u.id)throw std::runtime_error("Нельзя изменять собственную учётную запись этим способом");if(n==3||n==4){require_allowed(db,u,n==3?"user.block":"user.unblock");Stmt x(db,n==3?"UPDATE users SET status='blocked' WHERE id=?":"UPDATE users SET status='active',failed_login_attempts=0 WHERE id=?");x.integer(1,id);x.done();log_action(db,u.id,n==3?"user.block":"user.unblock","Изменён статус пользователя "+login);std::cout<<"Готово.\n";}else{require_allowed(db,u,"user.change_role");auto r=ask("Новая роль (client/employee/admin): ");if(r!="client"&&r!="employee"&&r!="admin")throw std::runtime_error("Недопустимая роль");if(r=="client"){Stmt profile(db,"SELECT 1 FROM clients WHERE user_id=?");profile.integer(1,id);if(!profile.row())throw std::runtime_error("Для назначения роли клиента сначала сотрудник должен создать клиентскую карточку");}Stmt x(db,"UPDATE users SET role_id=? WHERE id=?");x.integer(1,role_id(db,r));x.integer(2,id);x.done();log_action(db,u.id,"user.change_role","Изменена роль "+login+" на "+r);}}

// Выводит журнал действий или отдельный журнал событий безопасности.
void print_logs(sqlite3* db,bool security){Stmt q(db,security?"SELECT id,COALESCE(user_id,0),event_type,description,created_at FROM security_logs ORDER BY id":"SELECT id,COALESCE(user_id,0),operation_code,description,created_at FROM action_logs ORDER BY id");std::vector<std::vector<std::string>> rows;while(q.row())rows.push_back({std::to_string(q.n(0)),std::to_string(q.n(1)),q.s(2),q.s(3),q.s(4)});print_table({"ID","User ID","Событие","Описание","Дата"},rows);}
// Управляет матрицей прав ролей, сохраняя запрет на выдачу администратору банковских прав.
void manage_permissions(sqlite3* db,const UserInfo& u){
    require_allowed(db,u,"permissions.manage");
    for(;;){
        std::cout<<"\nУправление операциями и правами\n1 — показать матрицу прав\n2 — изменить право роли на операцию\n3 — включить/отключить операцию\n0 — назад\n";
        const auto action=number("Действие: ");
        if(action==0)return;
        if(action==1){
            Stmt q(db,"SELECT r.code,o.code,o.name,o.is_active,ro.is_allowed FROM role_operations ro JOIN roles r ON r.id=ro.role_id JOIN operations o ON o.id=ro.operation_id ORDER BY r.id,o.code");
            std::vector<std::vector<std::string>> rows;while(q.row())rows.push_back({q.s(0),q.s(1),q.s(2),q.n(3)?"да":"нет",q.n(4)?"да":"нет"});print_table({"Роль","Операция","Название","Активна","Разрешена"},rows);
        }else if(action==2){
            const auto role=ask("Роль (client/employee/admin): ");
            if(role!="client"&&role!="employee"&&role!="admin")throw std::runtime_error("Неизвестная роль");
            const auto operation=ask("Код операции: ");
            const auto value=number("Разрешить? 1 — да, 0 — нет: ");
            if(value>1)throw std::runtime_error("Введите 1 или 0");
            if(role=="admin"&&operation=="permissions.manage"&&value==0)
                throw std::runtime_error("Нельзя отключить право управления разрешениями для роли admin");
            // Администратору запрещено выдавать права на клиентские данные и банковские операции, даже через экран настройки ролей.
            if(role=="admin"&&value==1&&(operation.rfind("account.",0)==0||operation.rfind("card.",0)==0||operation.rfind("transaction.",0)==0||operation.rfind("client.",0)==0))
                throw std::runtime_error("Администратору запрещено предоставлять права на банковские операции и данные клиентов");
            Stmt q(db,"UPDATE role_operations SET is_allowed=? WHERE role_id=(SELECT id FROM roles WHERE code=?) AND operation_id=(SELECT id FROM operations WHERE code=?)");
            q.integer(1,value);q.text(2,role);q.text(3,operation);q.done();
            if(sqlite3_changes(db)!=1)throw std::runtime_error("Роль или операция не найдена");
            log_action(db,u.id,"permissions.manage","Изменено право "+role+" на "+operation+": "+(value?"разрешено":"запрещено"));
            std::cout<<"Право обновлено.\n";
        }else if(action==3){
            const auto operation=ask("Код операции: ");
            const auto value=number("Активировать? 1 — да, 0 — нет: ");
            if(value>1)throw std::runtime_error("Введите 1 или 0");
            if(operation=="permissions.manage"&&value==0)
                throw std::runtime_error("Нельзя отключить саму операцию управления разрешениями");
            Stmt q(db,"UPDATE operations SET is_active=? WHERE code=?");
            q.integer(1,value);q.text(2,operation);q.done();
            if(sqlite3_changes(db)!=1)throw std::runtime_error("Операция не найдена");
            log_action(db,u.id,"permissions.manage","Изменена доступность операции "+operation+": "+(value?"активна":"отключена"));
            std::cout<<"Доступность операции обновлена.\n";
        // Отказ пользователя от подтверждения переводит созданную операцию в cancelled без движения денег.
        }else{
            std::cout<<"Неизвестный пункт.\n";
        }
    }
}
// Определяет доступность действия по его списку кодов разрешений.
bool menu_item_allowed(sqlite3* db,const UserInfo& u,const MenuItem& item){
    for(const auto& operation:item.operations)if(allowed(db,u.role_id,operation))return true;
    return false;
}
// Рекурсивно скрывает недоступные действия и пустые группы меню для текущей роли.
std::vector<MenuItem> visible_menu_items(sqlite3* db,const UserInfo& u,const std::vector<MenuItem>& items){
    std::vector<MenuItem> visible;
    for(const auto& item:items){
        if(!item.children.empty()){
            auto children=visible_menu_items(db,u,item.children);
            if(!children.empty()){auto copy=item;copy.children=std::move(children);visible.push_back(std::move(copy));}
        }else if(menu_item_allowed(db,u,item)){
            visible.push_back(item);
        }
    }
    return visible;
}
using MenuHandlers=std::map<std::string,std::function<void()>>;
void show_not_implemented(){std::cout<<"Функция не реализована.\n";}
// Показывает один уровень меню, обрабатывает выбор, переход во вложенную группу и возврат назад.
void run_menu_level(sqlite3* db,const UserInfo& u,const std::vector<MenuItem>& source,const MenuHandlers& handlers,const std::string& title){
    for(;;){
        const auto items=visible_menu_items(db,u,source);
        std::cout<<"\n=== "<<title<<" ===\n";
        for(std::size_t i=0;i<items.size();++i)
            std::cout<<i+1<<" — "<<items[i].label<<(items[i].children.empty()?"":"  >")<<'\n';
        std::cout<<"0 — "<<(title=="Главное меню"?"выйти":"назад")<<'\n';
        const auto selected=number("Выбор: ");
        if(selected==0){clear_screen();return;}
        if(selected>items.size()){std::cout<<"Неизвестный пункт.\n";continue;}
        const auto& item=items[static_cast<std::size_t>(selected-1)];
        clear_screen();
        if(!item.children.empty()){
            run_menu_level(db,u,item.children,handlers,item.label);
            continue;
        }
        try{
            const auto handler=handlers.find(item.handler);
            if(handler==handlers.end())throw std::runtime_error("Не зарегистрирован обработчик операции: "+item.handler);
            if(!menu_item_allowed(db,u,item))throw std::runtime_error("Недостаточно прав для этой операции.");
            handler->second();
        }catch(const std::exception& e){
            log_technical(e.what());
            std::cout<<"ОШИБКА: "<<e.what()<<'\n';
        }
    }
}
// Связывает коды обработчиков конфигурационного меню с конкретными бизнес-сценариями.
MenuHandlers build_menu_handlers(sqlite3* db,const UserInfo& u,int cid){
    MenuHandlers h;
    h["client.view"]=[=]{
        if(u.role_code=="client"){require_allowed(db,u,"client.view");show_client(db,cid);}
        else {const int id=find_client(db,u);if(id)show_client(db,id);}
    };
    h["user.password"]=[=]{change_password(db,u);};
    h["client.create"]=[=]{create_client(db,u);};
    h["client.update"]=[=]{const int id=find_client(db,u);if(id)edit_client(db,u,id);};
    h["account.view"]=[=]{
        require_allowed(db,u,"account.view");
        const int id=u.role_code=="client"?cid:find_client(db,u);
        if(id)show_accounts(db,id);
    };
    h["account.open"]=[=]{
        require_allowed(db,u,"account.open");
        const int id=u.role_code=="client"?cid:find_client(db,u);
        if(id)open_account(db,u,id);
    };
    h["account.close"]=[=]{
        if(u.role_code=="client")request_account_close(db,u,cid);
        else process_close_requests(db,u);
    };
    h["account.block"]=[=]{const int id=find_client(db,u);if(id)set_account_status(db,u,id,"block");};
    h["account.unblock"]=[=]{const int id=find_client(db,u);if(id)set_account_status(db,u,id,"unblock");};
    h["card.view"]=[=]{
        require_allowed(db,u,"card.view");
        const int id=u.role_code=="client"?cid:find_client(db,u);
        if(id)show_cards(db,id);
    };
    h["card.issue"]=[=]{
        require_allowed(db,u,"card.issue");
        const int id=u.role_code=="client"?cid:find_client(db,u);
        if(id)issue_card(db,u,id);
    };
    h["card.block"]=[=]{
        const int id=u.role_code=="client"?cid:find_client(db,u);
        if(id)manage_card(db,u,id,"block");
    };
    h["card.unblock"]=[=]{const int id=find_client(db,u);if(id)manage_card(db,u,id,"unblock");};
    h["card.close"]=[=]{
        const int id=u.role_code=="client"?cid:find_client(db,u);
        if(id)manage_card(db,u,id,"close");
    };
    h["transaction.create"]=[]{show_not_implemented();};
    h["transaction.view"]=[]{show_not_implemented();};
    h["transaction.cancel"]=[]{show_not_implemented();};
    h["transaction.reverse"]=[]{show_not_implemented();};
    h["admin.users"]=[=]{user_admin(db,u);};
    h["admin.permissions"]=[=]{manage_permissions(db,u);};
    h["admin.audit"]=[=]{require_allowed(db,u,"audit.view");print_logs(db,false);};
    h["admin.security"]=[=]{require_allowed(db,u,"security_log.view");print_logs(db,true);};
    return h;
}
// Проверяет меню при запуске, чтобы каждый пункт действия ссылался на зарегистрированный обработчик.
void validate_menu_handlers(const std::vector<MenuItem>& items,const MenuHandlers& handlers){
    for(const auto& item:items){
        if(!item.children.empty())validate_menu_handlers(item.children,handlers);
        else if(handlers.find(item.handler)==handlers.end())
            throw std::runtime_error("В меню указан незарегистрированный обработчик: "+item.handler);
    }
}
// Запускает общее дерево меню с фильтрацией по правам конкретной роли.
void role_menu(sqlite3* db,const MenuConfig& menus,const UserInfo& u,int cid){
    const auto handlers=build_menu_handlers(db,u,cid);
    validate_menu_handlers(menus,handlers);
    run_menu_level(db,u,menus,handlers,"Главное меню");
}
}
// Основной цикл терминала: вход, обработка смены пароля и запуск меню по роли.
void run_cli(const Config& config,Database& database){try{const auto menus=parse_menu_json(config.menu_json);auto db=database.handle();std::cout<<"\n====================================\n BANK CLIENT — учебная банковская система\n====================================\n";for(;;){auto login=ask("Логин (пусто — выход): ");if(login.empty())return;auto password=ask_secret("Пароль: ");UserInfo u;if(!authenticate(db,login,password,u)){Stmt q(db,"SELECT id,failed_login_attempts,status FROM users WHERE login=?");q.text(1,login);if(q.row()){int id=static_cast<int>(q.n(0));int fails=static_cast<int>(q.n(1))+1;Stmt x(db,"UPDATE users SET failed_login_attempts=?,status=CASE WHEN ?>=5 THEN 'blocked' ELSE status END WHERE id=?");x.integer(1,fails);x.integer(2,fails);x.integer(3,id);x.done();log_security(db,id,"login_failed","Неудачная попытка входа");if(fails>=5)std::cout<<"Учётная запись заблокирована после пяти неудачных попыток.\n";}else log_security(db,0,"login_failed","Неудачный вход для неизвестного логина");std::cout<<"Неверный логин или пароль.\n";continue;}Stmt reset(db,"UPDATE users SET failed_login_attempts=0 WHERE id=?");reset.integer(1,u.id);reset.done();log_security(db,u.id,"login_success","Успешный вход");bool must_change_password=false;{Stmt must(db,"SELECT must_change_password FROM users WHERE id=?");must.integer(1,u.id);must_change_password=must.row()&&must.n(0);}if(must_change_password){std::cout<<"Требуется сменить временный пароль.\n";try{change_password(db,u);}catch(const std::exception&e){std::cout<<e.what()<<'\n';continue;}}try{if(u.role_code=="client"){int cid=client_for_user(db,u.id);if(!cid)throw std::runtime_error("Клиентская карточка не найдена");role_menu(db,menus,u,cid);}else if(u.role_code=="employee"||u.role_code=="admin")role_menu(db,menus,u,0);else throw std::runtime_error("Неизвестная роль пользователя");}catch(const std::exception&e){log_technical(e.what());std::cout<<"ОШИБКА: "<<e.what()<<'\n';}}}catch(const EndOfInput&){std::cout<<"\nЗавершение работы.\n";}}