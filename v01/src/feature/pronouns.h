#pragma once

// 代词（docs/GRAMMAR.md §3、docs/LINKER.md §5.7）：代词名是链接期的一张表，
// 表项说清"这一族是什么、装几个、要不要顺序、能不能重复、能不能继承"。
//
// 三件事在这里分开，一件也不许搅在一起：
//   代词名   —— 表项，静态，进 `.wmb` 的是它在用处选的那份次序结果/或者一个候选组
//   顺序     —— 表项字段 `compare` 一档：none / default / random / 比较函数名
//   挑选     —— `[代词, (a, b)][0]`，写在用处；`random` 的洗牌发生在装载那一刻
//
// 这张表里没有一条"挑哪一个"的规定：表项只说"这一组要不要顺序、按什么排"，
// 挑是用处的事。`random` 也不在这里洗——它只留一个标记，装载期才洗（docs/PLAYER.md §4.2）。

#include <cstddef>
#include <memory>
#include <string>
#include <vector>

namespace wm {

// 这一族装几个（docs/LINKER.md §5.7 表项 `card`）
enum class Card { one, many };

// 这一族是什么（值域由它定：对象 / 动作 / 组 / 资源）。v0.1 只有 group 在用。
enum class PronounTarget { object, action, group, resource };

// 比较函数：与 C++ 的三值约定一致，-1 / 0 / 1；0 表示"这两个不分先后"
using CompareFn = int (*)(const std::string&, const std::string&);

struct CompareMode {
    std::string name;
    CompareFn   fn = nullptr;
};

struct PronounDef {
    std::string               name;
    PronounTarget             target  = PronounTarget::group;
    Card                      card    = Card::one;
    std::string               compare = "default";   // none / default / random / 模式名
    bool                      repeat  = false;       // 一个访问号能不能绑好几次
    bool                      inherits = false;      // 没绑时能不能从外层拿
    std::vector<std::string>  params;               // 这个代词认的属性名
    std::vector<CompareMode>  modes;                // 这个代词能用的比较函数
};

// 内核代词表：一名一主（重名登记失败，链接层报 LNK2011）
const PronounDef* findPronoun(const std::string& name);
bool registerPronoun(const PronounDef& def);
const std::vector<PronounDef>& pronounTable();

// 内核给的一个比较函数样例（按字典序）。表项把它的名字填进 `modes` 才能用。
int compareLexical(const std::string& a, const std::string& b);

// 按 `compare` 把一串候选排好。返回 true 表示"这一组要装载期洗牌"（random），
// 此时 items 仍是账上原样——编译器不替播放期决定次序（docs/PLAYER.md §4.2）。
bool orderByCompare(const PronounDef& def, std::vector<std::string>& items);

// 绑定账：`into` 往这里记，`unbindPronoun` 从这里退（docs/GRAMMAR.md §3.2）。
// 账是编译期的东西，不进 `.wmb`：产物已经落在动作里，账只是"这个名字还能用多久"。
//
// **账按作用域分层**（docs/GRAMMAR.md §3「可继承」）：整张谱面一层，每个块再开一层子账。
// 进块时把外层账里、表项 `inherits` 为真的那些绑定**抄一份**给子账——这就是"下沉"。
// 抄是抄，不是引用：子账里解绑只退它自己那份，块外那份还在；块内新绑的也留在子账里，
// 出了块就看不见（往上不流）。所以 `inherits` 只回答"能不能往块内传"，
// 没声明它的代词，块里看不见块外的绑定，块里绑的块外也看不见。
struct PronounBind {
    std::string access;    // 访问号
    std::string product;   // 产物（本句宾语拼成的路径）
    double      at = 0.0;  // 绑定时刻（动作的起始时间）
};

struct PronounAccount {
    std::string                name;
    std::vector<PronounBind>   items;   // 账上原样：绑定边摊平边 append，不插位不重排
};

struct PronounAccounts {
    std::vector<PronounAccount>     list;
    std::shared_ptr<PronounAccounts> parent;   // 外一层（块外）；谱面层为空

    PronounAccount& open(const std::string& name);          // 取这个代词的账，没有就开一个
    PronounAccount* find(const std::string& name);
    const PronounAccount* find(const std::string& name) const;
    // 按对象路径退：所有代词里、产物以这一段开头的绑定全退掉（unbindPronoun 第四档）
    size_t unbindByPrefix(const std::string& prefix);
    // 外一层里有没有这个号（只查不抄）：给"绑在块外、而这一族没声明 inherits"报错用
    bool boundOutside(const std::string& name, const std::string& access) const;
};

// 进块：开一层子账。外层的绑定只有表项 `inherits` 为真的才抄下来，
// 抄下来的次序仍是账上原样（docs/COMPILER.md §2.4「下沉只按表」）
std::shared_ptr<PronounAccounts> childScope(const PronounAccounts& parent);

} // namespace wm
