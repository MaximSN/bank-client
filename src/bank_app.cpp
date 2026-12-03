#include "bank_app.hpp"
#include "auth.hpp"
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
#include <iostream>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>
#ifdef _WIN32
#include <conio.h>
#else
#include <termios.h>
#include <unistd.h>
#endif

namespace {
struct EndOfInput {};
struct Stmt {
    sqlite3_stmt* p{};
    Stmt(sqlite3* db, const char* sql) { if (sqlite3_prepare_v2(db, sql, -1, &p, nullptr) != SQLITE_OK) throw std::runtime_error(sqlite3_errmsg(db)); }
    ~Stmt(){ if(p) sqlite3_finalize(p); }
    Stmt(const Stmt&)=delete; Stmt& operator=(const Stmt&)=delete;
    void text(int i,const std::string& v){ sqlite3_bind_text(p,i,v.c_str(),-1,SQLITE_TRANSIENT); }
    void integer(int i,long long v){ sqlite3_bind_int64(p,i,v); }
    bool row(){ return sqlite3_step(p)==SQLITE_ROW; }
    void done(){ if(sqlite3_step(p)!=SQLITE_DONE) throw std::runtime_error(sqlite3_errmsg(sqlite3_db_handle(p))); }
    std::string s(int i) const { auto v=sqlite3_column_text(p,i); return v?reinterpret_cast<const char*>(v):""; }
    long long n(int i) const { return sqlite3_column_int64(p,i); }
};
void log_technical(const std::string& message){try{std::filesystem::create_directories("data");std::ofstream f("data/bank-client-errors.log",std::ios::app);if(f){const auto t=std::time(nullptr);char stamp[32];std::tm tm{};
#ifdef _WIN32
localtime_s(&tm,&t);
#else
localtime_r(&t,&tm);
#endif
std::strftime(stamp,sizeof(stamp),"%Y-%m-%d %H:%M:%S",&tm);f<<stamp<<" ERROR: "<<message<<'\n';}}catch(...) {}}
void exec(sqlite3* db,const char* sql){ char* e=nullptr; if(sqlite3_exec(db,sql,nullptr,nullptr,&e)!=SQLITE_OK){std::string m=e?e:"SQLite error";sqlite3_free(e);throw std::runtime_error(m);} }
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
std::string ask(const std::string& prompt){ std::cout<<prompt; std::string v; if(!std::getline(std::cin,v))throw EndOfInput{}; return v; }
std::string ask_secret(const std::string& prompt){std::cout<<prompt;std::string value;
#ifdef _WIN32
for(;;){int c=_getch();if(c=='\r'||c=='\n'){std::cout<<'\n';break;}if(c==8){if(!value.empty())value.pop_back();continue;}if(c>=32&&c<=126)value.push_back(static_cast<char>(c));}
#else
termios old_state{},new_state{};bool changed=tcgetattr(STDIN_FILENO,&old_state)==0;if(changed){new_state=old_state;new_state.c_lflag&=static_cast<tcflag_t>(~ECHO);tcsetattr(STDIN_FILENO,TCSAFLUSH,&new_state);}bool received=static_cast<bool>(std::getline(std::cin,value));if(changed){tcsetattr(STDIN_FILENO,TCSAFLUSH,&old_state);std::cout<<'\n';}if(!received)throw EndOfInput{};
#endif
return value;}
long long number(const std::string& prompt,long long min=0){ for(;;){auto s=ask(prompt); try{std::size_t p=0; auto n=std::stoll(s,&p); if(p==s.size()&&n>=min)return n;}catch(...){} std::cout<<"Введите целое число не меньше "<<min<<".\n";} }
std::string money(long long k){std::ostringstream o;const auto v=k<0?static_cast<std::uint64_t>(-(k+1))+1:static_cast<std::uint64_t>(k);if(k<0)o<<'-';o<<v/100<<','<<std::setw(2)<<std::setfill('0')<<v%100<<" RUB";return o.str();}
long long parse_money_value(const std::string& s){auto dot=s.find_first_of(".,");std::string whole=dot==std::string::npos?s:s.substr(0,dot);std::string frac=dot==std::string::npos?"":s.substr(dot+1);if(whole.empty()||frac.size()>2||(!frac.empty()&&!std::all_of(frac.begin(),frac.end(),[](unsigned char c){return std::isdigit(c);}))||!std::all_of(whole.begin(),whole.end(),[](unsigned char c){return std::isdigit(c);}))throw std::runtime_error("Некорректная денежная сумма");long long rub=std::stoll(whole);long long kop=frac.empty()?0:std::stoll(frac)*(frac.size()==1?10:1);if(rub>(std::numeric_limits<long long>::max()-kop)/100)throw std::runtime_error("Слишком большая сумма");return rub*100+kop;}
long long amount(const std::string& prompt){for(;;){auto s=ask(prompt);try{auto value=parse_money_value(s);if(value>0)return value;}catch(...){}std::cout<<"Введите положительную сумму, например 1250.50\n";}}
std::string random_digits(int count){std::vector<unsigned char>b(static_cast<size_t>(count));if(RAND_bytes(b.data(),count)!=1)throw std::runtime_error("Генератор случайных чисел недоступен");std::string s;for(auto x:b)s.push_back(static_cast<char>('0'+x%10));return s;}
void log_action(sqlite3* db,int uid,const std::string& code,const std::string& desc){Stmt q(db,"INSERT INTO action_logs(user_id,operation_code,description) VALUES(?,?,?)");q.integer(1,uid);q.text(2,code);q.text(3,desc);q.done();}
void log_security(sqlite3* db,int uid,const std::string& code,const std::string& desc){Stmt q(db,"INSERT INTO security_logs(user_id,event_type,description) VALUES(?,?,?)");if(uid)q.integer(1,uid);else sqlite3_bind_null(q.p,1);q.text(2,code);q.text(3,desc);q.done();}
bool allowed(sqlite3* db,int role,const std::string& code){Stmt q(db,"SELECT ro.is_allowed FROM role_operations ro JOIN operations o ON o.id=ro.operation_id WHERE ro.role_id=? AND o.code=? AND o.is_active=1");q.integer(1,role);q.text(2,code);return q.row()&&q.n(0)==1;}
void require_allowed(sqlite3* db,const UserInfo& u,const std::string& code){if(!allowed(db,u.role_id,code))throw std::runtime_error("Недостаточно прав для этой операции.");}
int role_id(sqlite3* db,const std::string& code){Stmt q(db,"SELECT id FROM roles WHERE code=?");q.text(1,code);if(!q.row())throw std::runtime_error("Неизвестная роль");return static_cast<int>(q.n(0));}
int client_for_user(sqlite3* db,int uid){Stmt q(db,"SELECT id FROM clients WHERE user_id=?");q.integer(1,uid);return q.row()?static_cast<int>(q.n(0)):0;}
struct Account{int id{},client{};std::string number,type,status;long long balance{};int allow_negative{};long long max_op{},daily_withdraw{},daily_transfer{};};
Account get_account(sqlite3* db,const std::string& num){Stmt q(db,"SELECT a.id,a.client_id,a.account_number,a.balance_kopecks,a.status,t.code,t.allow_negative_balance,COALESCE(t.max_operation_amount_kopecks,0),COALESCE(t.daily_withdrawal_limit_kopecks,0),COALESCE(t.daily_transfer_limit_kopecks,0) FROM accounts a JOIN account_types t ON t.id=a.account_type_id WHERE a.account_number=?");q.text(1,num);if(!q.row())throw std::runtime_error("Счёт не найден.");return{static_cast<int>(q.n(0)),static_cast<int>(q.n(1)),q.s(2),q.s(5),q.s(4),q.n(3),static_cast<int>(q.n(6)),q.n(7),q.n(8),q.n(9)};}
int account_type_id(sqlite3* db,const std::string& code){Stmt q(db,"SELECT id FROM account_types WHERE code=?");q.text(1,code);if(!q.row())throw std::runtime_error("Неизвестный тип счёта");return static_cast<int>(q.n(0));}
std::string account_type_name(const std::string& c){if(c=="current")return"Текущий";if(c=="savings")return"Накопительный";if(c=="deposit")return"Депозитный";return"Кредитный";}
void print_accounts(sqlite3* db,int cid){Stmt q(db,"SELECT a.account_number,t.name,a.balance_kopecks,a.status FROM accounts a JOIN account_types t ON t.id=a.account_type_id WHERE a.client_id=? ORDER BY a.id");q.integer(1,cid);std::cout<<"\nСчета клиента:\n";while(q.row())std::cout<<q.s(0)<<" | "<<q.s(1)<<" | "<<money(q.n(2))<<" | "<<q.s(3)<<'\n';}
void show_client(sqlite3* db,int cid){Stmt q(db,"SELECT c.full_name,c.birth_date,c.phone,c.email,u.login,u.status,u.created_at FROM clients c JOIN users u ON u.id=c.user_id WHERE c.id=?");q.integer(1,cid);if(!q.row())throw std::runtime_error("Карточка клиента не найдена");std::cout<<"\nФИО: "<<q.s(0)<<"\nДата рождения: "<<q.s(1)<<"\nТелефон: "<<q.s(2)<<"\nEmail: "<<q.s(3)<<"\nЛогин: "<<q.s(4)<<"\nСтатус учётной записи: "<<q.s(5)<<"\nСоздана: "<<q.s(6)<<"\n";print_accounts(db,cid);Stmt cards(db,"SELECT c.card_number,c.status,c.expires_at,COALESCE(c.block_reason,''),COALESCE(c.block_description,''),COALESCE(u.login,'') FROM cards c JOIN accounts a ON a.id=c.account_id LEFT JOIN users u ON u.id=c.blocked_by_user_id WHERE a.client_id=? ORDER BY c.id");cards.integer(1,cid);std::cout<<"\nКарты клиента:\n";while(cards.row()){std::cout<<cards.s(0)<<" | "<<cards.s(1)<<" | действует до "<<cards.s(2);if(cards.s(1)=="blocked")std::cout<<" | причина: "<<cards.s(4)<<" | инициатор: "<<cards.s(5);std::cout<<'\n';}}
void list_history(sqlite3* db,int cid,bool all){(void)all;auto from=ask("Дата с ГГГГ-ММ-ДД (Enter — без фильтра): ");auto to=ask("Дата по ГГГГ-ММ-ДД (Enter — без фильтра): ");auto type=ask("Тип (deposit/withdraw/transfer_own/transfer_internal/external_card/external_details/reversal; Enter — все): ");auto status=ask("Статус (created/completed/rejected/cancelled; Enter — все): ");auto minv=ask("Минимальная сумма RUB (Enter — без ограничения): ");auto maxv=ask("Максимальная сумма RUB (Enter — без ограничения): ");auto account=ask("Номер счёта (частично; Enter — все): ");std::string sql="SELECT DISTINCT x.id,x.type,x.amount_kopecks,x.status,datetime(x.created_at,'localtime'),COALESCE(a.account_number,''),COALESCE(b.account_number,''),COALESCE(x.description,''),COALESCE(x.rejection_reason,''),COALESCE(x.recipient_details,'') FROM transactions x LEFT JOIN accounts a ON a.id=x.source_account_id LEFT JOIN accounts b ON b.id=x.destination_account_id WHERE (x.client_id=? OR EXISTS(SELECT 1 FROM accounts own WHERE own.client_id=? AND (own.id=x.source_account_id OR own.id=x.destination_account_id))) AND (?='' OR date(x.created_at,'localtime')>=date(?)) AND (?='' OR date(x.created_at,'localtime')<=date(?)) AND (?='' OR x.type=?) AND (?='' OR x.status=?) AND (?='' OR x.amount_kopecks>=?) AND (?='' OR x.amount_kopecks<=?) AND (?='' OR COALESCE(a.account_number,'') LIKE '%'||?||'%' OR COALESCE(b.account_number,'') LIKE '%'||?||'%') ORDER BY x.id DESC";Stmt q(db,sql.c_str());int i=1;q.integer(i++,cid);q.integer(i++,cid);q.text(i++,from);q.text(i++,from);q.text(i++,to);q.text(i++,to);q.text(i++,type);q.text(i++,type);q.text(i++,status);q.text(i++,status);q.text(i++,minv);q.integer(i++,minv.empty()?0:parse_money_value(minv));q.text(i++,maxv);q.integer(i++,maxv.empty()?0:parse_money_value(maxv));q.text(i++,account);q.text(i++,account);q.text(i++,account);std::cout<<"\nID | Тип | Сумма | Статус | Дата | Счёт-источник | Счёт-получатель | Описание | Причина отказа | Реквизиты\n";while(q.row())std::cout<<q.n(0)<<" | "<<q.s(1)<<" | "<<money(q.n(2))<<" | "<<q.s(3)<<" | "<<q.s(4)<<" | "<<q.s(5)<<" | "<<q.s(6)<<" | "<<q.s(7)<<" | "<<q.s(8)<<" | "<<q.s(9)<<'\n';}

bool strong_password(const std::string& p){return p.size()>=8&&std::any_of(p.begin(),p.end(),[](unsigned char c){return std::isupper(c);})&&std::any_of(p.begin(),p.end(),[](unsigned char c){return std::islower(c);})&&std::any_of(p.begin(),p.end(),[](unsigned char c){return std::isdigit(c);})&&std::any_of(p.begin(),p.end(),[](unsigned char c){return !std::isalnum(c);});}
void create_user(sqlite3* db,const UserInfo& actor,const std::string& role,const std::string& login,const std::string& pass,bool force_change=false){if(login.empty()||!strong_password(pass))throw std::runtime_error("Логин обязателен; пароль должен содержать минимум 8 символов, верхний и нижний регистр, цифру и спецсимвол.");Stmt q(db,"INSERT INTO users(role_id,login,password_hash,must_change_password) VALUES(?,?,?,?)");q.integer(1,role_id(db,role));q.text(2,login);auto h=hash_password(pass);q.text(3,h);q.integer(4,force_change?1:0);q.done();log_action(db,actor.id,"user.create","Создана учётная запись роли "+role+", логин "+login);}
void create_client(sqlite3* db,const UserInfo& actor){require_allowed(db,actor,"client.create");auto login=ask("Логин клиента (номер квартиры/идентификатор): ");auto pass=ask_secret("Временный пароль (минимум 8 символов): ");auto name=ask("ФИО: ");auto birth=ask("Дата рождения (ГГГГ-ММ-ДД): ");auto phone=ask("Телефон: ");auto email=ask("Email: ");exec(db,"BEGIN IMMEDIATE");try{create_user(db,actor,"client",login,pass,true);Stmt q(db,"INSERT INTO clients(user_id,full_name,birth_date,phone,email) SELECT id,?,?,?,? FROM users WHERE login=?");q.text(1,name);q.text(2,birth);q.text(3,phone);q.text(4,email);q.text(5,login);q.done();exec(db,"COMMIT");std::cout<<"Клиент создан. При первом входе потребуется сменить пароль.\n";}catch(...){exec(db,"ROLLBACK");throw;}}
int find_client(sqlite3* db,const UserInfo& u){require_allowed(db,u,"client.view_any");auto term=ask("Поиск по ФИО, телефону, email или логину: ");Stmt q(db,"SELECT c.id,u.login,c.full_name,c.phone,c.email FROM clients c JOIN users u ON u.id=c.user_id JOIN roles r ON r.id=u.role_id WHERE r.code='client' AND (c.full_name LIKE '%'||?||'%' OR c.phone LIKE '%'||?||'%' OR c.email LIKE '%'||?||'%' OR u.login LIKE '%'||?||'%' OR EXISTS(SELECT 1 FROM accounts a WHERE a.client_id=c.id AND a.account_number LIKE '%'||?||'%') OR EXISTS(SELECT 1 FROM cards ca JOIN accounts aa ON aa.id=ca.account_id WHERE aa.client_id=c.id AND ca.card_number LIKE '%'||?||'%')) ORDER BY c.id");for(int i=1;i<=6;++i)q.text(i,term);std::vector<int> ids;while(q.row()){ids.push_back(static_cast<int>(q.n(0)));std::cout<<q.n(0)<<" | "<<q.s(1)<<" | "<<q.s(2)<<" | "<<q.s(3)<<" | "<<q.s(4)<<'\n';}if(ids.empty()){std::cout<<"Ничего не найдено.\n";return 0;}return static_cast<int>(number("ID клиента (0 — отмена): "));}
void edit_client(sqlite3* db,const UserInfo& u,int cid){require_allowed(db,u,"client.update");Stmt q(db,"SELECT full_name,birth_date,phone,email FROM clients WHERE id=?");q.integer(1,cid);if(!q.row())throw std::runtime_error("Клиент не найден");auto name=ask("ФИО ["+q.s(0)+"]: ");auto birth=ask("Дата рождения ["+q.s(1)+"]: ");auto phone=ask("Телефон ["+q.s(2)+"]: ");auto email=ask("Email ["+q.s(3)+"]: ");Stmt u1(db,"UPDATE clients SET full_name=?,birth_date=?,phone=?,email=? WHERE id=?");u1.text(1,name.empty()?q.s(0):name);u1.text(2,birth.empty()?q.s(1):birth);u1.text(3,phone.empty()?q.s(2):phone);u1.text(4,email.empty()?q.s(3):email);u1.integer(5,cid);u1.done();log_action(db,u.id,"client.update","Изменена карточка клиента ID "+std::to_string(cid));}
void open_account(sqlite3* db,const UserInfo& u,int cid){
    require_allowed(db,u,"account.open");
    std::cout<<"Тип счёта: 1 — текущий, 2 — накопительный, 3 — депозитный, 4 — кредитный\n";
    auto n=number("Выберите тип: ",1);
    if(n>4)throw std::runtime_error("Неверный тип счёта");
    const char* types[]={"current","current","savings","deposit","credit"};
    auto num="40817"+random_digits(15);
    Transaction tx(db);
    require_allowed(db,u,"account.open");
    Stmt client(db,"SELECT 1 FROM clients WHERE id=?");
    client.integer(1,cid);
    if(!client.row())throw std::runtime_error("Клиент не найден");
    Stmt q(db,"INSERT INTO accounts(client_id,account_type_id,account_number,balance_kopecks,status) VALUES(?,?,?,0,'active')");
    q.integer(1,cid);
    q.integer(2,account_type_id(db,types[n]));
    q.text(3,num);
    q.done();
    auto account_id=sqlite3_last_insert_rowid(db);
    log_action(db,u.id,"account.open","Открыт счёт ID "+std::to_string(account_id));
    tx.commit();
    std::cout<<"Открыт счёт "<<num<<" ("<<account_type_name(types[n])<<")\n";
}
void issue_card(sqlite3* db,const UserInfo& u,int cid){
    require_allowed(db,u,"card.issue");
    print_accounts(db,cid);
    auto num=ask("Номер счёта для выпуска дебетовой карты: ");
    auto card="4"+random_digits(15);
    Transaction tx(db);
    require_allowed(db,u,"card.issue");
    auto a=get_account(db,num);
    if(a.client!=cid)throw std::runtime_error("Счёт принадлежит другому клиенту");
    if(a.status!="active")throw std::runtime_error("Счёт не активен");
    Stmt q(db,"INSERT INTO cards(account_id,card_number,expires_at,status) VALUES(?,?,date('now','+3 years'),'active')");
    q.integer(1,a.id);
    q.text(2,card);
    q.done();
    log_action(db,u.id,"card.issue","Выпущена карта для счёта ID "+std::to_string(a.id));
    tx.commit();
    std::cout<<"Карта выпущена: "<<card<<" (тестовый номер)\n";
}
void set_account_status(sqlite3* db,const UserInfo& u){
    auto op=ask("1 — заблокировать, 2 — разблокировать, 3 — закрыть: ");
    if(op=="3")require_allowed(db,u,"account.close");
    else if(op=="1")require_allowed(db,u,"account.block");
    else if(op=="2")require_allowed(db,u,"account.unblock");
    else throw std::runtime_error("Неизвестное действие");
    auto num=ask("Номер счёта: ");
    Transaction tx(db);
    if(op=="3")require_allowed(db,u,"account.close");
    else if(op=="1")require_allowed(db,u,"account.block");
    else require_allowed(db,u,"account.unblock");
    auto a=get_account(db,num);
    if(op=="3"){
        if(a.balance!=0)throw std::runtime_error("Закрытие возможно только при нулевом балансе");
        if(a.status=="closed")throw std::runtime_error("Счёт уже закрыт");
        Stmt q(db,"UPDATE accounts SET status='closed',closed_at=CURRENT_TIMESTAMP WHERE id=? AND status<>'closed' AND balance_kopecks=0");
        q.integer(1,a.id);
        q.done();
        if(sqlite3_changes(db)!=1)throw std::runtime_error("Состояние счёта изменилось; повторите операцию");
        Stmt c(db,"UPDATE cards SET status='closed' WHERE account_id=? AND status<>'closed'");
        c.integer(1,a.id);
        c.done();
        log_action(db,u.id,"account.close","Закрыт счёт ID "+std::to_string(a.id));
    }else if(op=="1"){
        if(a.status!="active")throw std::runtime_error("Заблокировать можно только активный счёт");
        Stmt q(db,"UPDATE accounts SET status='blocked' WHERE id=? AND status='active'");
        q.integer(1,a.id);
        q.done();
        if(sqlite3_changes(db)!=1)throw std::runtime_error("Состояние счёта изменилось; повторите операцию");
        Stmt c(db,"UPDATE cards SET status='blocked',block_reason='account_block',block_description='Блокировка связанного счёта',blocked_by_user_id=? WHERE account_id=? AND status='active'");
        c.integer(1,u.id);
        c.integer(2,a.id);
        c.done();
        log_action(db,u.id,"account.block","Заблокирован счёт ID "+std::to_string(a.id));
    }else{
        if(a.status!="blocked")throw std::runtime_error("Разблокировать можно только заблокированный счёт");
        Stmt q(db,"UPDATE accounts SET status='active' WHERE id=? AND status='blocked'");
        q.integer(1,a.id);
        q.done();
        if(sqlite3_changes(db)!=1)throw std::runtime_error("Состояние счёта изменилось; повторите операцию");
        Stmt c(db,"UPDATE cards SET status='active',block_reason=NULL,block_description=NULL,blocked_by_user_id=NULL WHERE account_id=? AND status='blocked' AND block_reason='account_block'");
        c.integer(1,a.id);
        c.done();
        log_action(db,u.id,"account.unblock","Разблокирован счёт ID "+std::to_string(a.id));
    }
    tx.commit();
    std::cout<<"Статус обработан.\n";
}
void manage_card(sqlite3* db,const UserInfo& u,int cid){
    auto op=ask("1 — блокировать, 2 — разблокировать, 3 — закрыть: ");
    if(op=="1")require_allowed(db,u,u.role_code=="client"?"card.block_own":"card.block_any");
    else if(op=="2")require_allowed(db,u,"card.unblock");
    else if(op=="3")require_allowed(db,u,"card.close");
    else throw std::runtime_error("Неизвестное действие");
    auto card=ask("Номер карты: ");
    std::string reason="user_request";
    std::string description="Блокировка по инициативе клиента";
    if(op=="1"&&u.role_code!="client"){
        std::cout<<"Причина блокировки: 1 — инициатива сотрудника/администратора, 2 — подозрение на мошенничество, 3 — утеря/кража, 4 — иная причина\n";
        auto choice=number("Причина: ",1);
        if(choice==1){
            reason=u.role_code=="admin"?"admin_request":"employee_request";
            description=u.role_code=="admin"?"Блокировка по инициативе администратора":"Блокировка по инициативе сотрудника";
        }else if(choice==2){
            reason="fraud";
            description="Подозрение на мошенничество";
        }else if(choice==3){
            reason="lost_stolen";
            description="Утеря или кража";
        }else if(choice==4){
            reason="other";
            description=ask("Пояснение: ");
            if(description.empty())throw std::runtime_error("Для иной причины обязательно пояснение");
        }else throw std::runtime_error("Неизвестная причина");
    }
    Transaction tx(db);
    if(op=="1")require_allowed(db,u,u.role_code=="client"?"card.block_own":"card.block_any");
    else if(op=="2")require_allowed(db,u,"card.unblock");
    else require_allowed(db,u,"card.close");
    Stmt q(db,"SELECT c.id,c.status,a.client_id,a.status FROM cards c JOIN accounts a ON a.id=c.account_id WHERE c.card_number=?");
    q.text(1,card);
    if(!q.row())throw std::runtime_error("Карта не найдена");
    int id=static_cast<int>(q.n(0));
    int owner=static_cast<int>(q.n(2));
    auto status=q.s(1);
    auto account_status=q.s(3);
    if(u.role_code=="client"&&owner!=cid)throw std::runtime_error("Можно управлять только собственной картой");
    if(op=="1"){
        if(status=="closed")throw std::runtime_error("Карта закрыта");
        if(status!="active")throw std::runtime_error("Карта уже заблокирована");
        Stmt x(db,"UPDATE cards SET status='blocked',block_reason=?,block_description=?,blocked_by_user_id=? WHERE id=? AND status='active'");
        x.text(1,reason);
        x.text(2,description);
        x.integer(3,u.id);
        x.integer(4,id);
        x.done();
    }else if(op=="2"){
        if(account_status=="blocked")throw std::runtime_error("Сначала необходимо разблокировать счёт");
        if(status!="blocked")throw std::runtime_error("Карта не заблокирована");
        Stmt x(db,"UPDATE cards SET status='active',block_reason=NULL,block_description=NULL,blocked_by_user_id=NULL WHERE id=? AND status='blocked'");
        x.integer(1,id);
        x.done();
    }else{
        if(status=="closed")throw std::runtime_error("Карта уже закрыта");
        Stmt x(db,"UPDATE cards SET status='closed' WHERE id=? AND status<>'closed'");
        x.integer(1,id);
        x.done();
    }
    if(sqlite3_changes(db)!=1)throw std::runtime_error("Состояние карты изменилось; повторите операцию");
    log_action(db,u.id,"card.status","Изменён статус карты ID "+std::to_string(id));
    tx.commit();
    std::cout<<"Статус карты обновлён.\n";
}
long long daily_sum(sqlite3* db,int cid,const std::string& type,const std::string& kind){Stmt q(db,"SELECT COALESCE(SUM(t.amount_kopecks),0) FROM transactions t JOIN accounts a ON a.id=t.source_account_id JOIN account_types at ON at.id=a.account_type_id WHERE t.client_id=? AND at.code=? AND t.status='completed' AND date(t.completed_at,'localtime')=date('now','localtime') AND ((?='withdraw' AND t.type='withdraw') OR (?='transfer' AND t.type IN ('transfer_own','transfer_internal','external_card','external_details')))");q.integer(1,cid);q.text(2,type);q.text(3,kind);q.text(4,kind);return q.row()?q.n(0):0;}
struct RejectedTransaction : std::runtime_error { using std::runtime_error::runtime_error; };
void create_transaction(sqlite3* db,const UserInfo& u,int cid){
    std::cout<<"1 — пополнение\n2 — списание\n3 — перевод между своими счетами\n4 — перевод другому клиенту\n5 — платёж по карте\n6 — оплата по реквизитам\n";
    auto choice=number("Тип операции: ",1);
    if(choice>6)throw std::runtime_error("Неверный тип операции");
    const char* types[]={"","deposit","withdraw","transfer_own","transfer_internal","external_card","external_details"};
    const std::string type=types[choice];
    const long long value=amount("Сумма RUB: ");
    std::string source,dest,details,desc;
    int src=0,dst=0;
    if(choice!=1){source=ask("Счёт списания: ");auto a=get_account(db,source);src=a.id;}
    if(choice==1){dest=ask("Счёт пополнения: ");auto a=get_account(db,dest);dst=a.id;}
    else if(choice==3||choice==4){dest=ask(choice==3?"Ваш счёт-получатель: ":"Номер счёта получателя: ");auto b=get_account(db,dest);dst=b.id;}
    else {details=ask(choice==5?"Номер карты получателя (тестовый платёж): ":"Реквизиты получателя: ");if(details.empty())throw std::runtime_error("Реквизиты обязательны");}
    desc=ask("Назначение/описание (необязательно): ");

    Account preliminary_source{},preliminary_destination{},preliminary_policy{};
    if(src)preliminary_source=get_account(db,source);
    if(dst)preliminary_destination=get_account(db,dest);
    preliminary_policy=src?preliminary_source:preliminary_destination;
    bool preliminary_override=preliminary_policy.max_op>0&&value>preliminary_policy.max_op;
    if(src&&choice==2&&preliminary_source.daily_withdraw>0&&daily_sum(db,cid,preliminary_policy.type,"withdraw")+value>preliminary_source.daily_withdraw)preliminary_override=true;
    if(src&&(choice==3||choice==4||choice==5||choice==6)&&preliminary_source.daily_transfer>0&&daily_sum(db,cid,preliminary_policy.type,"transfer")+value>preliminary_source.daily_transfer)preliminary_override=true;
    std::string override_reason;
    if(preliminary_override&&u.role_code=="employee"){
        override_reason=ask("Причина обхода лимита (обязательно): ");
        if(override_reason.empty())throw std::runtime_error("Не указана причина обхода лимита");
    }

    std::cout<<"\nПроверка операции\nТип: "<<type<<"\nСумма: "<<money(value)<<"\nСчёт списания: "<<(src?preliminary_source.number:"—")<<"\nСчёт зачисления: "<<(dst?preliminary_destination.number:"—")<<"\nПолучатель: "<<(details.empty()?"—":details)<<"\nОписание: "<<desc<<"\nПодтвердить выполнение? (да/нет): ";
    std::string confirm;
    if(!std::getline(std::cin,confirm))throw EndOfInput{};
    const bool approved=confirm=="да"||confirm=="д"||confirm=="yes";

    Transaction tx(db);
    Account source_account{},destination_account{},policy_account{};
    if(src)source_account=get_account(db,source);
    if(dst)destination_account=get_account(db,dest);
    policy_account=src?source_account:destination_account;
    auto reject=[&](const std::string& reason){
        Stmt ins(db,"INSERT INTO transactions(type,amount_kopecks,source_account_id,destination_account_id,initiator_user_id,client_id,recipient_details,status,description,rejection_reason) VALUES(?,?,?,?,?,?,?,'rejected',?,?)");
        ins.text(1,type);ins.integer(2,value);if(src)ins.integer(3,src);else sqlite3_bind_null(ins.p,3);if(dst)ins.integer(4,dst);else sqlite3_bind_null(ins.p,4);ins.integer(5,u.id);ins.integer(6,cid);if(details.empty())sqlite3_bind_null(ins.p,7);else ins.text(7,details);ins.text(8,desc);ins.text(9,reason);ins.done();
        log_action(db,u.id,"transaction."+type,"Операция отклонена: "+reason);
        tx.commit();
        throw RejectedTransaction(reason);
    };
    if(policy_account.client!=cid)reject("Счёт не принадлежит выбранному клиенту");
    if(policy_account.status!="active")reject("Счёт не активен");
    if(src&&source_account.balance<value&&!source_account.allow_negative)reject("Недостаточно средств");
    if(choice==5){Stmt active_card(db,"SELECT 1 FROM cards WHERE account_id=? AND status='active' AND date(expires_at)>=date('now')");active_card.integer(1,src);if(!active_card.row())reject("Для оплаты картой нужна активная и неистёкшая карта этого счёта");}
    if(dst&&destination_account.status!="active")reject("Счёт получателя не активен");
    if(choice==3&&destination_account.client!=cid)reject("Для перевода между своими счетами укажите свой счёт");
    if(choice==4&&destination_account.client==cid)reject("Для собственного перевода выберите пункт 3");
    const std::string opcode="transaction."+type;
    if(!allowed(db,u.role_id,opcode))reject("Недостаточно прав для этой операции");
    Stmt typeop(db,"SELECT 1 FROM account_type_operations x JOIN account_types t ON t.id=x.account_type_id JOIN operations o ON o.id=x.operation_id WHERE t.code=? AND o.code=?");
    typeop.text(1,policy_account.type);typeop.text(2,opcode);
    if(!typeop.row())reject("Операция запрещена для данного типа счёта");
    if(dst&&src){Stmt destination_typeop(db,"SELECT 1 FROM account_type_operations x JOIN account_types t ON t.id=x.account_type_id JOIN operations o ON o.id=x.operation_id WHERE t.id=(SELECT account_type_id FROM accounts WHERE id=?) AND o.code=?");destination_typeop.integer(1,dst);destination_typeop.text(2,opcode);if(!destination_typeop.row())reject("Тип счёта получателя не поддерживает этот вид перевода");}
    bool limit_override=policy_account.max_op>0&&value>policy_account.max_op;
    if(src&&choice==2&&source_account.daily_withdraw==0)reject("Списание запрещено нулевым суточным лимитом этого типа счёта");
    if(src&&(choice==3||choice==4||choice==5||choice==6)&&source_account.daily_transfer==0)reject("Переводы и платежи запрещены нулевым суточным лимитом этого типа счёта");
    if(src&&choice==2&&source_account.daily_withdraw>0&&daily_sum(db,cid,policy_account.type,"withdraw")+value>source_account.daily_withdraw)limit_override=true;
    if(src&&(choice==3||choice==4||choice==5||choice==6)&&source_account.daily_transfer>0&&daily_sum(db,cid,policy_account.type,"transfer")+value>source_account.daily_transfer)limit_override=true;
    if(limit_override&&u.role_code!="employee")reject("Превышен лимит операции");
    if(limit_override&&override_reason.empty())throw std::runtime_error("Лимит изменился после предварительной проверки. Повторите операцию и укажите причину обхода лимита.");
    if(!override_reason.empty())desc+=" [Обход лимита сотрудником: "+override_reason+"]";

    Stmt ins(db,"INSERT INTO transactions(type,amount_kopecks,source_account_id,destination_account_id,initiator_user_id,client_id,recipient_details,status,description) VALUES(?,?,?,?,?,?,?,'created',?)");
    ins.text(1,type);ins.integer(2,value);if(src)ins.integer(3,src);else sqlite3_bind_null(ins.p,3);if(dst)ins.integer(4,dst);else sqlite3_bind_null(ins.p,4);ins.integer(5,u.id);ins.integer(6,cid);if(details.empty())sqlite3_bind_null(ins.p,7);else ins.text(7,details);ins.text(8,desc);ins.done();
    const auto id=sqlite3_last_insert_rowid(db);
    if(approved){
        if(src){Stmt x(db,"UPDATE accounts SET balance_kopecks=balance_kopecks-? WHERE id=?");x.integer(1,value);x.integer(2,src);x.done();}
        if(dst){Stmt x(db,"UPDATE accounts SET balance_kopecks=balance_kopecks+? WHERE id=?");x.integer(1,value);x.integer(2,dst);x.done();}
        Stmt x(db,"UPDATE transactions SET status='completed',completed_at=CURRENT_TIMESTAMP WHERE id=? AND status='created'");x.integer(1,id);x.done();
        if(sqlite3_changes(db)!=1)throw std::runtime_error("Не удалось завершить операцию");
        std::cout<<"Операция выполнена.\n";
    }else{
        if(!allowed(db,u.role_id,"transaction.cancel"))reject("Нет права отменять созданную операцию");
        Stmt x(db,"UPDATE transactions SET status='cancelled' WHERE id=? AND status='created'");x.integer(1,id);x.done();
        if(sqlite3_changes(db)!=1)throw std::runtime_error("Не удалось отменить операцию");
        std::cout<<"Операция отменена.\n";
    }
    log_action(db,u.id,"transaction."+type,"Обработана операция №"+std::to_string(id));
    tx.commit();
}

void cancel_pending_transactions(sqlite3* db,const UserInfo& u,int cid){
    require_allowed(db,u,"transaction.cancel");
    Stmt q(db,"SELECT id,type,amount_kopecks,created_at,COALESCE(description,'') FROM transactions WHERE status='created' AND ((?='client' AND client_id=? AND initiator_user_id=?) OR (?='employee' AND initiator_user_id=?)) ORDER BY id");
    q.text(1,u.role_code);q.integer(2,cid);q.integer(3,u.id);q.text(4,u.role_code);q.integer(5,u.id);
    std::vector<long long> ids;
    std::cout<<"ID | Тип | Сумма | Дата | Описание\n";
    while(q.row()){ids.push_back(q.n(0));std::cout<<q.n(0)<<" | "<<q.s(1)<<" | "<<money(q.n(2))<<" | "<<q.s(3)<<" | "<<q.s(4)<<'\\n';}
    if(ids.empty()){std::cout<<"Нет созданных операций для отмены.\n";return;}
    auto id=number("ID операции для отмены (0 — назад): ");
    if(!id)return;
    Transaction tx(db);
    require_allowed(db,u,"transaction.cancel");
    Stmt update(db,"UPDATE transactions SET status='cancelled' WHERE id=? AND status='created' AND ((?='client' AND client_id=? AND initiator_user_id=?) OR (?='employee' AND initiator_user_id=?))");
    update.integer(1,id);update.text(2,u.role_code);update.integer(3,cid);update.integer(4,u.id);update.text(5,u.role_code);update.integer(6,u.id);update.done();
    if(sqlite3_changes(db)!=1)throw std::runtime_error("Операция не найдена или её нельзя отменить");
    log_action(db,u.id,"transaction.cancel","Отменена созданная операция №"+std::to_string(id));
    tx.commit();
    std::cout<<"Операция отменена.\n";
}

void reverse_transaction(sqlite3* db,const UserInfo& u){
    require_allowed(db,u,"transaction.reverse");
    auto id=number("ID выполненной операции для сторнирования: ",1);
    Transaction tx(db);
    require_allowed(db,u,"transaction.reverse");
    Stmt q(db,"SELECT amount_kopecks,source_account_id,destination_account_id,client_id,type,status FROM transactions WHERE id=?");
    q.integer(1,id);
    if(!q.row()||q.s(5)!="completed"||q.s(4)=="reversal")throw std::runtime_error("Выполненная операция не найдена");
    Stmt prior(db,"SELECT 1 FROM transactions WHERE reversal_of_id=?");
    prior.integer(1,id);
    if(prior.row())throw std::runtime_error("Операция уже сторнирована");
    auto value=q.n(0);
    int src=static_cast<int>(q.n(1)),dst=static_cast<int>(q.n(2)),cid=static_cast<int>(q.n(3));
    if(src==0&&dst==0)throw std::runtime_error("Невозможно автоматически сторнировать внешнюю операцию без счёта");
    int reverse_src=dst,reverse_dst=src;
    if(reverse_src){
        Stmt b(db,"SELECT balance_kopecks,status FROM accounts WHERE id=?");
        b.integer(1,reverse_src);
        if(!b.row()||b.s(1)!="active"||b.n(0)<value)throw std::runtime_error("На счёте получателя недостаточно средств или счёт не активен");
    }
    if(reverse_dst){
        Stmt b(db,"SELECT status FROM accounts WHERE id=?");
        b.integer(1,reverse_dst);
        if(!b.row()||b.s(0)!="active")throw std::runtime_error("Счёт для возврата не активен");
    }
    if(reverse_src){Stmt x(db,"UPDATE accounts SET balance_kopecks=balance_kopecks-? WHERE id=?");x.integer(1,value);x.integer(2,reverse_src);x.done();}
    if(reverse_dst){Stmt x(db,"UPDATE accounts SET balance_kopecks=balance_kopecks+? WHERE id=?");x.integer(1,value);x.integer(2,reverse_dst);x.done();}
    Stmt ins(db,"INSERT INTO transactions(type,amount_kopecks,source_account_id,destination_account_id,initiator_user_id,client_id,reversal_of_id,status,description,completed_at) VALUES('reversal',?,?,?,?,?,?,'completed',?,CURRENT_TIMESTAMP)");
    ins.integer(1,value);if(reverse_src)ins.integer(2,reverse_src);else sqlite3_bind_null(ins.p,2);if(reverse_dst)ins.integer(3,reverse_dst);else sqlite3_bind_null(ins.p,3);ins.integer(4,u.id);ins.integer(5,cid);ins.integer(6,id);ins.text(7,"Сторнирование операции №"+std::to_string(id));ins.done();
    log_action(db,u.id,"transaction.reverse","Сторнирована операция №"+std::to_string(id));
    tx.commit();
    std::cout<<"Создана обратная операция.\n";
}

void change_password(sqlite3* db,const UserInfo& u){require_allowed(db,u,"user.change_password");auto old=ask_secret("Текущий пароль: ");Stmt q(db,"SELECT password_hash FROM users WHERE id=?");q.integer(1,u.id);if(!q.row()||!verify_password(old,q.s(0)))throw std::runtime_error("Неверный текущий пароль");auto p=ask_secret("Новый пароль: ");if(!strong_password(p))throw std::runtime_error("Пароль должен содержать минимум 8 символов, верхний и нижний регистр, цифру и спецсимвол");auto h=hash_password(p);Stmt x(db,"UPDATE users SET password_hash=?,must_change_password=0,failed_login_attempts=0 WHERE id=?");x.text(1,h);x.integer(2,u.id);x.done();log_action(db,u.id,"user.change_password","Пользователь изменил пароль");std::cout<<"Пароль изменён.\n";}
void cancel_pending_transactions(sqlite3* db,const UserInfo& u,int cid){require_allowed(db,u,"transaction.cancel");Stmt q(db,"SELECT id,type,amount_kopecks,created_at,COALESCE(description,'') FROM transactions WHERE status='created' AND ((?='client' AND client_id=? AND initiator_user_id=?) OR (?='employee' AND initiator_user_id=?)) ORDER BY id");q.text(1,u.role_code);q.integer(2,cid);q.integer(3,u.id);q.text(4,u.role_code);q.integer(5,u.id);std::vector<long long> ids;std::cout<<"ID | Тип | Сумма | Дата | Описание\n";while(q.row()){ids.push_back(q.n(0));std::cout<<q.n(0)<<" | "<<q.s(1)<<" | "<<money(q.n(2))<<" | "<<q.s(3)<<" | "<<q.s(4)<<'\n';}if(ids.empty()){std::cout<<"Нет созданных операций для отмены.\n";return;}auto id=number("ID операции для отмены (0 — назад): ");if(!id)return;Stmt update(db,"UPDATE transactions SET status='cancelled' WHERE id=? AND status='created' AND ((?='client' AND client_id=? AND initiator_user_id=?) OR (?='employee' AND initiator_user_id=?))");update.integer(1,id);update.text(2,u.role_code);update.integer(3,cid);update.integer(4,u.id);update.text(5,u.role_code);update.integer(6,u.id);update.done();if(sqlite3_changes(db)==0)throw std::runtime_error("Операция не найдена или её нельзя отменить");log_action(db,u.id,"transaction.cancel","Отменена созданная операция №"+std::to_string(id));std::cout<<"Операция отменена.\n";}
void reset_client_password(sqlite3* db,const UserInfo& u){require_allowed(db,u,"user.password_reset");if(u.role_code!="employee")throw std::runtime_error("Сброс пароля клиента выполняет сотрудник");auto login=ask("Логин клиента: ");Stmt q(db,"SELECT u.id,r.code FROM users u JOIN roles r ON r.id=u.role_id WHERE u.login=?");q.text(1,login);if(!q.row()||q.s(1)!="client")throw std::runtime_error("Клиентская учётная запись не найдена");auto pass=ask_secret("Новый временный пароль (минимум 8 символов): ");if(!strong_password(pass))throw std::runtime_error("Пароль должен содержать минимум 8 символов, верхний и нижний регистр, цифру и спецсимвол");auto h=hash_password(pass);Stmt x(db,"UPDATE users SET password_hash=?,must_change_password=1,failed_login_attempts=0,status='active' WHERE id=?");x.text(1,h);x.integer(2,q.n(0));x.done();log_action(db,u.id,"user.password_reset","Сброшен пароль клиентской учётной записи "+login);log_security(db,static_cast<int>(q.n(0)),"password_reset","Пароль сброшен сотрудником");std::cout<<"Пароль сброшен. При следующем входе клиент должен задать новый пароль.\n";}
void request_account_close(sqlite3* db,const UserInfo& u,int cid){require_allowed(db,u,"account.close_request");auto num=ask("Номер счёта для запроса закрытия: ");auto a=get_account(db,num);if(a.client!=cid)throw std::runtime_error("Это не ваш счёт");if(a.status=="closed")throw std::runtime_error("Счёт уже закрыт");Stmt pending(db,"SELECT 1 FROM account_close_requests WHERE account_id=? AND status='pending'");pending.integer(1,a.id);if(pending.row())throw std::runtime_error("Для этого счёта уже есть ожидающий запрос");Stmt q(db,"INSERT INTO account_close_requests(account_id,client_id,status) VALUES(?,?,'pending')");q.integer(1,a.id);q.integer(2,cid);q.done();log_action(db,u.id,"account.close_request","Создан запрос на закрытие счёта ID "+std::to_string(sqlite3_last_insert_rowid(db)));std::cout<<"Запрос передан сотруднику. Счёт будет закрыт после проверки нулевого баланса.\n";}
void process_close_requests(sqlite3* db,const UserInfo& u){
    require_allowed(db,u,"account.close");
    Stmt q(db,"SELECT r.id,a.account_number,a.balance_kopecks,c.full_name FROM account_close_requests r JOIN accounts a ON a.id=r.account_id JOIN clients c ON c.id=r.client_id WHERE r.status='pending' ORDER BY r.id");
    std::cout<<"ID запроса | Счёт | Баланс | Клиент\n";
    while(q.row())std::cout<<q.n(0)<<" | "<<q.s(1)<<" | "<<money(q.n(2))<<" | "<<q.s(3)<<'\n';
    Stmt count(db,"SELECT COUNT(*) FROM account_close_requests WHERE status='pending'");
    if(!count.row()||count.n(0)==0){
        std::cout<<"Нет ожидающих запросов.\n";
        return;
    }
    auto id=number("ID запроса (0 — отмена): ");
    if(!id)return;
    Transaction tx(db);
    require_allowed(db,u,"account.close");
    Stmt request(db,"SELECT account_id FROM account_close_requests WHERE id=? AND status='pending'");
    request.integer(1,id);
    if(!request.row())throw std::runtime_error("Запрос уже обработан или не найден");
    int aid=static_cast<int>(request.n(0));
    Stmt account(db,"SELECT balance_kopecks FROM accounts WHERE id=? AND status<>'closed'");
    account.integer(1,aid);
    if(!account.row())throw std::runtime_error("Счёт не найден или уже закрыт");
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
void reverse_transaction(sqlite3* db,const UserInfo& u){require_allowed(db,u,"transaction.reverse");auto id=number("ID выполненной операции для сторнирования: ",1);exec(db,"BEGIN IMMEDIATE");try{Stmt q(db,"SELECT amount_kopecks,source_account_id,destination_account_id,client_id,type,status FROM transactions WHERE id=?");q.integer(1,id);if(!q.row()||q.s(5)!="completed"||q.s(4)=="reversal")throw std::runtime_error("Выполненная операция не найдена");Stmt prior(db,"SELECT 1 FROM transactions WHERE reversal_of_id=?");prior.integer(1,id);if(prior.row())throw std::runtime_error("Операция уже сторнирована");auto value=q.n(0);int src=static_cast<int>(q.n(1)),dst=static_cast<int>(q.n(2)),cid=static_cast<int>(q.n(3));if(src==0&&dst==0)throw std::runtime_error("Невозможно автоматически сторнировать внешнюю операцию без счёта");int reverse_src=dst,reverse_dst=src;if(reverse_src){Stmt b(db,"SELECT balance_kopecks,status FROM accounts WHERE id=?");b.integer(1,reverse_src);if(!b.row()||b.s(1)!="active"||b.n(0)<value)throw std::runtime_error("На счёте получателя недостаточно средств или счёт не активен");}if(reverse_dst){Stmt b(db,"SELECT status FROM accounts WHERE id=?");b.integer(1,reverse_dst);if(!b.row()||b.s(0)!="active")throw std::runtime_error("Счёт для возврата не активен");}if(reverse_src){Stmt x(db,"UPDATE accounts SET balance_kopecks=balance_kopecks-? WHERE id=?");x.integer(1,value);x.integer(2,reverse_src);x.done();}if(reverse_dst){Stmt x(db,"UPDATE accounts SET balance_kopecks=balance_kopecks+? WHERE id=?");x.integer(1,value);x.integer(2,reverse_dst);x.done();}Stmt ins(db,"INSERT INTO transactions(type,amount_kopecks,source_account_id,destination_account_id,initiator_user_id,client_id,reversal_of_id,status,description,completed_at) VALUES('reversal',?,?,?,?,?,?,'completed',?,CURRENT_TIMESTAMP)");ins.integer(1,value);if(reverse_src)ins.integer(2,reverse_src);else sqlite3_bind_null(ins.p,2);if(reverse_dst)ins.integer(3,reverse_dst);else sqlite3_bind_null(ins.p,3);ins.integer(4,u.id);ins.integer(5,cid);ins.integer(6,id);ins.text(7,"Сторнирование операции №"+std::to_string(id));ins.done();log_action(db,u.id,"transaction.reverse","Сторнирована операция №"+std::to_string(id));exec(db,"COMMIT");std::cout<<"Создана обратная операция.\n";}catch(...){exec(db,"ROLLBACK");throw;}}

void user_admin(sqlite3* db,const UserInfo& u){std::cout<<"1 — создать сотрудника\n2 — создать администратора\n3 — блокировать учётную запись\n4 — разблокировать учётную запись\n5 — изменить роль\n";auto n=number("Действие: ",1);if(n==1||n==2){require_allowed(db,u,n==1?"user.create_employee":"user.create_admin");auto login=ask("Логин: ");auto pass=ask_secret("Пароль: ");if(pass.size()<8)throw std::runtime_error("Минимум 8 символов");create_user(db,u,n==1?"employee":"admin",login,pass);std::cout<<"Учётная запись создана.\n";return;}auto login=ask("Логин пользователя: ");Stmt q(db,"SELECT id,role_id,status FROM users WHERE login=?");q.text(1,login);if(!q.row())throw std::runtime_error("Пользователь не найден");int id=static_cast<int>(q.n(0));if(n==3||n==4){require_allowed(db,u,n==3?"user.block":"user.unblock");if(u.role_code=="employee"){Stmt r(db,"SELECT code FROM roles WHERE id=?");r.integer(1,q.n(1));if(!r.row()||r.s(0)!="client")throw std::runtime_error("Сотрудник может управлять только клиентскими учётками");}Stmt x(db,n==3?"UPDATE users SET status='blocked' WHERE id=?":"UPDATE users SET status='active',failed_login_attempts=0 WHERE id=?");x.integer(1,id);x.done();log_action(db,u.id,n==3?"user.block":"user.unblock","Изменён статус пользователя "+login);std::cout<<"Готово.\n";}else if(n==5){require_allowed(db,u,"user.change_role");auto r=ask("Новая роль (client/employee/admin): ");if(r!="client"&&r!="employee"&&r!="admin")throw std::runtime_error("Недопустимая роль");if(r=="client"){Stmt profile(db,"SELECT 1 FROM clients WHERE user_id=?");profile.integer(1,id);if(!profile.row())throw std::runtime_error("Для назначения роли клиента сначала сотрудник должен создать клиентскую карточку");}Stmt x(db,"UPDATE users SET role_id=? WHERE id=?");x.integer(1,role_id(db,r));x.integer(2,id);x.done();log_action(db,u.id,"user.change_role","Изменена роль "+login+" на "+r);}else throw std::runtime_error("Неверное действие");}
void manage_client_login_status(sqlite3* db,const UserInfo& u){auto login=ask("Логин клиента: ");Stmt q(db,"SELECT u.id FROM users u JOIN roles r ON r.id=u.role_id WHERE u.login=? AND r.code='client'");q.text(1,login);if(!q.row())throw std::runtime_error("Клиентская учётная запись не найдена");int id=static_cast<int>(q.n(0));auto op=ask("1 — заблокировать, 2 — разблокировать: ");if(op=="1")require_allowed(db,u,"user.block");else if(op=="2")require_allowed(db,u,"user.unblock");else throw std::runtime_error("Неизвестное действие");Stmt x(db,op=="1"?"UPDATE users SET status='blocked' WHERE id=?":"UPDATE users SET status='active',failed_login_attempts=0 WHERE id=?");x.integer(1,id);x.done();log_action(db,u.id,op=="1"?"user.block":"user.unblock",(op=="1"?"Заблокирована":"Разблокирована")+std::string(" клиентская учётная запись ID ")+std::to_string(id));std::cout<<"Статус учётной записи обновлён.\\n";}
void print_logs(sqlite3* db,bool security){Stmt q(db,security?"SELECT id,COALESCE(user_id,0),event_type,description,created_at FROM security_logs ORDER BY id":"SELECT id,COALESCE(user_id,0),operation_code,description,created_at FROM action_logs ORDER BY id");std::cout<<"ID | User ID | Событие | Описание | Дата\n";while(q.row())std::cout<<q.n(0)<<" | "<<q.n(1)<<" | "<<q.s(2)<<" | "<<q.s(3)<<" | "<<q.s(4)<<'\n';}
void client_menu(sqlite3* db,const UserInfo& u,int cid){for(;;){std::cout<<"\n=== ЛИЧНЫЙ КАБИНЕТ ===\n1 — моя карточка и счета\n2 — денежная операция\n3 — история операций\n4 — управление картой\n5 — изменить пароль\n6 — запросить закрытие счёта\n7 — отменить созданную операцию\n0 — выйти\n";auto n=number("Выбор: ");try{if(n==0)return;if(n==1){require_allowed(db,u,"client.view_own");show_client(db,cid);}else if(n==2)create_transaction(db,u,cid);else if(n==3){require_allowed(db,u,"transaction.view_own");list_history(db,cid,false);}else if(n==4)manage_card(db,u,cid);else if(n==5)change_password(db,u);else if(n==6)request_account_close(db,u,cid);else if(n==7)cancel_pending_transactions(db,u,cid);else std::cout<<"Неизвестный пункт.\n";}catch(const std::exception&e){log_technical(e.what());std::cout<<"ОШИБКА: "<<e.what()<<'\n';}}}
void employee_menu(sqlite3* db,const UserInfo& u){for(;;){std::cout<<"\n=== РАБОЧЕЕ МЕСТО СОТРУДНИКА ===\n1 — создать клиента\n2 — найти клиента и открыть карточку\n3 — редактировать карточку клиента\n4 — открыть счёт клиенту\n5 — выпустить карту клиенту\n6 — статус счёта\n7 — статус карты\n8 — операция от имени клиента\n9 — история операций клиента\n10 — сбросить пароль клиента\n11 — обработать запросы закрытия счетов\n12 — сторнировать операцию\n13 — отменить созданную операцию\n14 — блокировать/разблокировать клиента\n0 — выйти\n";auto n=number("Выбор: ");try{if(n==0)return;if(n==1)create_client(db,u);else if(n>=2&&n<=5){int cid=find_client(db,u);if(!cid)continue;if(n==2)show_client(db,cid);else if(n==3)edit_client(db,u,cid);else if(n==4)open_account(db,u,cid);else issue_card(db,u,cid);}else if(n==6)set_account_status(db,u);else if(n==7)manage_card(db,u,0);else if(n==8){int cid=find_client(db,u);if(cid)create_transaction(db,u,cid);}else if(n==9){int cid=find_client(db,u);if(cid){require_allowed(db,u,"transaction.view_all");list_history(db,cid,true);}}else if(n==10)reset_client_password(db,u);else if(n==11)process_close_requests(db,u);else if(n==12)reverse_transaction(db,u);else if(n==13)cancel_pending_transactions(db,u,0);else if(n==14)manage_client_login_status(db,u);else std::cout<<"Неизвестный пункт.\n";}catch(const std::exception&e){log_technical(e.what());std::cout<<"ОШИБКА: "<<e.what()<<'\n';}}}
void admin_menu(sqlite3* db,const UserInfo& u){for(;;){std::cout<<"\n=== АДМИНИСТРИРОВАНИЕ ===\n1 — управление учётными записями\n2 — журнал действий\n3 — журнал безопасности\n4 — справочник операций и прав\n5 — управление картой (блокировка/закрытие)\n6 — блокировка/разблокировка счёта\n7 — параметры банковских продуктов\n0 — выйти\n";auto n=number("Выбор: ");try{if(n==0)return;if(n==1)user_admin(db,u);else if(n==2){require_allowed(db,u,"audit.view");print_logs(db,false);}else if(n==3){require_allowed(db,u,"security_log.view");print_logs(db,true);}else if(n==4){Stmt q(db,"SELECT o.code,o.name,r.code,ro.is_allowed FROM role_operations ro JOIN operations o ON o.id=ro.operation_id JOIN roles r ON r.id=ro.role_id ORDER BY o.code,r.id");while(q.row())std::cout<<q.s(0)<<" | "<<q.s(1)<<" | "<<q.s(2)<<" | "<<(q.n(3)?"разрешено":"запрещено")<<'\n';}else if(n==5)manage_card(db,u,0);else if(n==6)set_account_status(db,u);else if(n==7){require_allowed(db,u,"audit.view");Stmt p(db,"SELECT code,name,allow_negative_balance,max_operation_amount_kopecks,daily_withdrawal_limit_kopecks,daily_transfer_limit_kopecks FROM account_types ORDER BY id");std::cout<<"Тип | Название | Отрицательный баланс | Максимум операции | Суточные списания | Суточные переводы\n";while(p.row()){auto code=p.s(0);std::cout<<code<<" | "<<p.s(1)<<" | "<<(p.n(2)?"да":"нет")<<" | "<<money(p.n(3))<<" | "<<money(p.n(4))<<" | "<<money(p.n(5))<<"\nОперации: ";Stmt ops(db,"SELECT o.code FROM account_type_operations x JOIN account_types t ON t.id=x.account_type_id JOIN operations o ON o.id=x.operation_id WHERE t.code=? ORDER BY o.code");ops.text(1,code);while(ops.row())std::cout<<ops.s(0)<<" ";std::cout<<'\n';}}else std::cout<<"Неизвестный пункт.\n";}catch(const std::exception&e){log_technical(e.what());std::cout<<"ОШИБКА: "<<e.what()<<'\n';}}}
}
void run_cli(const Config&,Database& database){try{auto db=database.handle();std::cout<<"\n====================================\n BANK CLIENT — учебная банковская система\n====================================\n";for(;;){auto login=ask("Логин (пусто — выход): ");if(login.empty())return;auto password=ask_secret("Пароль: ");UserInfo u;if(!authenticate(db,login,password,u)){Stmt q(db,"SELECT id,failed_login_attempts,status FROM users WHERE login=?");q.text(1,login);if(q.row()){int id=static_cast<int>(q.n(0));int fails=static_cast<int>(q.n(1))+1;Stmt x(db,"UPDATE users SET failed_login_attempts=?,status=CASE WHEN ?>=5 THEN 'blocked' ELSE status END WHERE id=?");x.integer(1,fails);x.integer(2,fails);x.integer(3,id);x.done();log_security(db,id,"login_failed","Неудачная попытка входа");if(fails>=5)std::cout<<"Учётная запись заблокирована после пяти неудачных попыток.\n";}else log_security(db,0,"login_failed","Неудачный вход для неизвестного логина");std::cout<<"Неверный логин или пароль.\n";continue;}Stmt reset(db,"UPDATE users SET failed_login_attempts=0 WHERE id=?");reset.integer(1,u.id);reset.done();log_security(db,u.id,"login_success","Успешный вход");Stmt must(db,"SELECT must_change_password FROM users WHERE id=?");must.integer(1,u.id);if(must.row()&&must.n(0)){std::cout<<"Требуется сменить временный пароль.\n";try{change_password(db,u);}catch(const std::exception&e){std::cout<<e.what()<<'\n';continue;}}try{if(u.role_code=="client"){int cid=client_for_user(db,u.id);if(!cid)throw std::runtime_error("Клиентская карточка не найдена");client_menu(db,u,cid);}else if(u.role_code=="employee")employee_menu(db,u);else if(u.role_code=="admin")admin_menu(db,u);else throw std::runtime_error("Неизвестная роль пользователя");}catch(const std::exception&e){log_technical(e.what());std::cout<<"ОШИБКА: "<<e.what()<<'\n';}}}catch(const EndOfInput&){std::cout<<"\nЗавершение работы.\n";}}