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
