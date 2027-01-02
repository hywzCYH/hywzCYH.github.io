// FiN.cpp  —  版本 1.0.0
// 输出风格 v3：E8_MAX 与 10 个 SCORE_MAX 均由「值行 + 4 空格缩进的 Name= 行」组成，
//   并列最高值的所有名字全部列出；其后 10 行 SCORE_CNT[标签>=高阈值]=个数 为高评分统计；
//   末尾 SPEED= 行供 publish 估算总测号量；
//   达标纯名字行仍不带任何 Name= 提示符或系数。默认战队 HYWZ。
// 本版新增 SPD <- NrD/pd0（10 族），系数取自 asundersquall/pbb-new2 7.1.1 的 MODEL_PD0[1124]，
//   用 x1(SP1) 特征、无前置门控、不 *100；高评分阈值只做统计计数，不参与达标筛选。
// 阈值运行时化：--score-thresholds / --high-thresholds 各接 10 个逗号分隔非负整数，
//   默认值与 kScoreThresholds / kHighThresholds 完全一致；e8>=652 门控与全部计算口径不变。
// e8 阈值运行时化：--e8-threshold 接非负有限数值，默认 652；同时用于门控提前退出与达标判断。
// 基于 ForiOsNature_fast_3(1).cpp（fast 版第三轮加速版的时间驱动/参数化改造）继续扩展：
//   1) 按时间跑（steady_clock 截止）、战队/前缀运行时化、全局 E8 与评分最大值输出；
//   2) 本版新增 SPnew-2（HtmlTools 评分页 SCoption=4）的 5 项评分：
//        SCP <- NrD/cp0 (model_cp0), SFZ <- NrD/fp0 (model_fp0), SWC <- NrD/wc0 (model_wc0),
//        SFS <- NrD/fs0 (model_fs0), SPJ <- NrD/pj0 (model_pj0)
//      系数取自 HtmlTools/model.js，与本仓库 NrD/ 下原有 5 个系数文件同源。
//   3) 原有 4 个评分族（SPP/SQP/SQD/SCQD）的算法、系数、阈值、取整口径完全不变；
//      SPnew-2 使用自己的特征向量（skill_para 衰减表、x[37] 60 门限、shadow 公式 B），
//      两套特征各自生成 1124 项（常数 + 46 线性 + 二次项，跳过规则相同），互不干扰。
//   4) 新 5 项与原有 4 项定位完全等价：既输出 SCORE_MAX 最大值，也参与达标纯名字判断。
//      达标口径保持 e8>=652 且 9 项中至少一项达到对应阈值；
//      新 5 项阈值（SCP/SFZ/SWC/SFS/SPJ）= 4100/4200/4100/4000/4100，
//      原有 4 项阈值（SPP/SQP/SQD/SCQD）= 5400/6200/8000/4000 不变。
// 保留核心：KSA 多链交错、抽取提前退出、shadow 建表复用、栈缓冲拼接、
//           4 个评分模型计算顺序、二次项跳过规则、cqd3 与 rawScores[3] 的 max 逻辑、*100 取整口径。
// v1.0.0 性能修订：统计归并改为每线程无锁 LocalStats + 线程结束一次 merge，
//   消除逐号码 mutex 争用；归并语义（E8 更高清空并列/相等追加、各评分取最大、名字集合）
//   与逐号加锁版完全一致，固定区间 202 万/1000 万号逐行 diff 通过。
// v1.0.0 性能修订 2（KSA 与热点路径）：
//   a) 10 个模型系数按特征项转置为 coefByTerm[1124][10]，门控通过分支由 10 次独立
//      点积循环合并为单次遍历 + 多累加器；每通道的 i=0..1123 加法序列不变，逐位等价。
//   b) ksaMulti 的 lane 维改为模板递归展开（KsaLane），st 用 uint8_t 自然回绕，
//      让 st/地址成为编译期常量与独立寄存器，强化多链交错掩盖访存延迟的效果。
//   c) properties() 的 10 元素 std::sort 改为全寄存器插入排序网络（45 比较，已校验），
//      消除每候选的迭代器/函数调用开销；lo[3..6] 之和与原版逐位一致。
//   以上均不改变 KSA 交换序列、抽取规则、特征构造、模型系数、取整与阈值口径。
//
// 编译: g++ -O3 -march=native -funroll-loops -std=c++17 -pthread -Wall -Wextra -Wpedantic 'FiN.cpp' -o ForiOsNature_fast_3
// 可调: -DF3_LANES=6..8  -DF3_VAL_T=8|16|32
#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <cstdlib>
#include <exception>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <limits>
#include <mutex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#ifndef F3_LANES
#define F3_LANES 6
#endif
#ifndef F3_VAL_T
#define F3_VAL_T 8
#endif

namespace {

constexpr int kPermutationSize = 256;
constexpr int kNameBaseSize = 128;
constexpr int kPropsNeed = 31;
constexpr int kSkillCount = 40;
constexpr int kFeatureCount = 46;
constexpr int kModelSize = 1124;
constexpr long long kBlockSize = 20000;
constexpr int kThreadCount = 4;
constexpr double kE8Threshold = 652.0;
// 10 项达标阈值，按 kAllScoreLabels 槽位绑定：原 5 族(x1) + SPnew-2 五族(x2)
constexpr std::array<int, 10> kScoreThresholds{
    5400, 6200, 8000, 8800, 4000, 4100, 4200, 4100, 4000, 4100};
// 10 项高评分统计阈值（只计数、不参与达标筛选），顺序同 kAllScoreLabels
constexpr std::array<int, 10> kHighThresholds{
    6000, 6800, 8400, 9300, 4300, 4700, 4700, 4700, 4700, 4700};
constexpr std::array<std::string_view, 5> kModelFiles{
    "NrD/qp0", "NrD/qd0", "NrD/pp0", "NrD/pd0", "NrD/cqd0"};
// 10 个输出标签，与 kModelFiles / kNewModelFiles 的槽位一一对应：
//   槽0 SQP <- NrD/qp0、槽1 SQD <- NrD/qd0、槽2 SPP <- NrD/pp0、槽3 SPD <- NrD/pd0、
//   槽4 SCQD <- cqd0+cqd3
//   槽5 SCP <- cp0、槽6 SFZ(表单占位符 SFP) <- fp0、槽7 SWC <- wc0、
//   槽8 SFS(表单占位符 SRH) <- fs0、槽9 SPJ <- pj0
// 即「s** 标签对应去掉 s 的文件名」（SCQD 对应多个）；顺序取自 HtmlTools main.js
// soption==3 的 SQP/SQD/SPP/SCQD 与 soption==4 的 SCP/SFZ/SWC/SFS/SPJ 输出串。
// 注意：kScoreThresholds 按槽位绑定，与网页版 lim[0..4] 顺序一致，不随标签名变化。
constexpr std::array<std::string_view, 10> kAllScoreLabels{
    "SQP", "SQD", "SPP", "SPD", "SCQD", "SCP", "SFZ", "SWC", "SFS", "SPJ"};
// SPnew-2 的 5 个模型文件（顺序与 kAllScoreLabels 后 5 项一一对应）
constexpr std::array<std::string_view, 5> kNewModelFiles{
    "NrD/cp0", "NrD/fp0", "NrD/wc0", "NrD/fs0", "NrD/pj0"};
// SPnew-2 技能衰减系数表（skill 0..24），对应 main.js 的 skill_para
constexpr std::array<double, 25> kSpNew2SkillPara{
    1, 1, 1, 0.5, 0.75, 0.75, 1, 1, 0.75, 0.5, 1, 1, 1, 0.75, 1, 0.75,
    0.2, 1, 0.75, 0.5, 0.3, 0.75, 0.75, 0.3, 0.75};
// 前缀长度保护：栈缓冲容量 = 最长前缀 + 1 个空格 + 号码位数 + 余量
constexpr int kMaxPrefixLen = 200;
constexpr int kNumDigits = 24;
constexpr int kBufCap = kMaxPrefixLen + 1 + kNumDigits + 16;

#if F3_VAL_T == 8
using ValT = uint8_t;
#elif F3_VAL_T == 16
using ValT = uint16_t;
#else
using ValT = uint32_t;
#endif

using Model = std::array<double, kModelSize>;
using Features = std::array<double, kFeatureCount>;

// 每线程各自 buildTeam：thread_local 使各线程写自己的表，shadow 复用本线程表，保持线程安全
alignas(64) thread_local ValT g_teamBase[kPermutationSize];

struct Models {
    std::array<Model, 5> scores{};       // x1 语义的 5 族：qp0 / qd0 / pp0 / pd0 / cqd0
    Model cqd3{};                        // SCQD 补充
    std::array<Model, 5> newScores{};    // SPnew-2：cp0 / fp0 / wc0 / fs0 / pj0
    // 同一特征项 i 的 11 个模型系数连续存放：coefByTerm[i][s]
    // 通道 0..4 = x1 五族、5..9 = x2 五族、10 = cqd3。只改布局，不改系数值、不改累加顺序。
    std::array<std::array<double, 11>, kModelSize> coefByTerm{};
};

struct Candidate {
    double e8 = 0.0;
    std::array<int, 10> scores{};  // 0..4 为 x1 五族(含 SPD)；5..9 为 SPnew-2 五族
};

struct Name;
inline void ksaOne(Name& n);
template <int L> inline void ksaMulti(Name (&ns)[L]);

struct Name {
    alignas(64) ValT value[kPermutationSize];
    alignas(64) unsigned char kb[kPermutationSize];
    alignas(64) uint8_t nameBase[kNameBaseSize];
    int skills[kSkillCount];
    int frequencies[kSkillCount];
    int p = 0;
    int q = 0;
    long long num = 0;
    int len = 0;
    int pos = 0;
    int count = 0;

    // 建表：与原版逐语句一致，每线程只建一次供该线程所有实例共用
    void buildTeam(const std::string_view team) {
        if (team.size() >= static_cast<size_t>(kPermutationSize)) {
            throw std::runtime_error("--team 过长");
        }
        int teamBytes[kPermutationSize] = {0};
        for (size_t i = 0; i < team.size(); ++i) {
            teamBytes[i] = static_cast<unsigned char>(team[i]) - 256;
        }
        const int teamLength = static_cast<int>(team.size()) + 1;
        uint8_t tb[kPermutationSize];
        for (int i = 0; i < kPermutationSize; ++i) tb[i] = static_cast<uint8_t>(i);
        int state = 0;
        for (int i = 0; i < kPermutationSize; ++i) {
            if (i % teamLength != 0) state += teamBytes[i % teamLength - 1];
            state += tb[i];
            state = ((state % kPermutationSize) + kPermutationSize) % kPermutationSize;
            std::swap(tb[state], tb[i]);
        }
        for (int i = 0; i < kPermutationSize; ++i) g_teamBase[i] = static_cast<ValT>(tb[i]);
    }

    // 密钥序列 kb[i] = (i % L == 0) ? 0 : (unsigned char)fb[i % L - 1]，周期 L
    static void buildKeySchedule(unsigned char* kb, const char* fb, int len) {
        const int L = len + 1;
        const int base = L < kPermutationSize ? L : kPermutationSize;
        kb[0] = 0;
        for (int j = 1; j < base; ++j) kb[j] = static_cast<unsigned char>(fb[j - 1]);
        for (int f = base; f < kPermutationSize; ) {
            const int n = std::min(f, kPermutationSize - f);
            std::memcpy(kb + f, kb, static_cast<size_t>(n));
            f += n;
        }
    }

    void beginLoad(const char* fb, const int len) {
        std::memcpy(value, g_teamBase, sizeof(value));
        buildKeySchedule(kb, fb, len);
    }

    void finishLoad() {
        std::memset(nameBase, 0, kNameBaseSize);
        count = 0; pos = 0;
        extract(kPropsNeed);
    }

    inline void extract(const int need) {
        for (; pos < kPermutationSize && count < need; ++pos) {
            const int t = (static_cast<int>(value[pos]) * 181 + 160) & 0xFF;
            nameBase[count] = static_cast<uint8_t>(t & 63);
            count += static_cast<int>(static_cast<unsigned>(t - 89) < 128u);
        }
        if (count < need) nameBase[count] = 0;
    }

    void load(const char* fb, const int len) {
        beginLoad(fb, len);
        ksaOne(*this);
        finishLoad();
    }

    static int median3(int a, int b, int c) {
        if (a > b) std::swap(a, b);
        if (b > c) std::swap(b, c);
        if (a > b) std::swap(a, b);
        return b;
    }

    std::array<int, 8> properties() const {
        std::array<int, 8> result{};
        // 10 元素插入排序网络（全寄存器、无 std::sort 迭代器/函数调用开销）；结果对 10 个数完全有序
        int lo[10];
        for (int i = 0; i < 10; ++i) lo[i] = static_cast<int>(nameBase[i]);
        auto cmpswap = [](int& a, int& b) { if (a > b) { const int t = a; a = b; b = t; } };
        cmpswap(lo[0],lo[1]); cmpswap(lo[1],lo[2]); cmpswap(lo[0],lo[1]); cmpswap(lo[2],lo[3]); cmpswap(lo[1],lo[2]); 
        cmpswap(lo[0],lo[1]); cmpswap(lo[3],lo[4]); cmpswap(lo[2],lo[3]); cmpswap(lo[1],lo[2]); cmpswap(lo[0],lo[1]); 
        cmpswap(lo[4],lo[5]); cmpswap(lo[3],lo[4]); cmpswap(lo[2],lo[3]); cmpswap(lo[1],lo[2]); cmpswap(lo[0],lo[1]); 
        cmpswap(lo[5],lo[6]); cmpswap(lo[4],lo[5]); cmpswap(lo[3],lo[4]); cmpswap(lo[2],lo[3]); cmpswap(lo[1],lo[2]); 
        cmpswap(lo[0],lo[1]); cmpswap(lo[6],lo[7]); cmpswap(lo[5],lo[6]); cmpswap(lo[4],lo[5]); cmpswap(lo[3],lo[4]); 
        cmpswap(lo[2],lo[3]); cmpswap(lo[1],lo[2]); cmpswap(lo[0],lo[1]); cmpswap(lo[7],lo[8]); cmpswap(lo[6],lo[7]); 
        cmpswap(lo[5],lo[6]); cmpswap(lo[4],lo[5]); cmpswap(lo[3],lo[4]); cmpswap(lo[2],lo[3]); cmpswap(lo[1],lo[2]); 
        cmpswap(lo[0],lo[1]); cmpswap(lo[8],lo[9]); cmpswap(lo[7],lo[8]); cmpswap(lo[6],lo[7]); cmpswap(lo[5],lo[6]); 
        cmpswap(lo[4],lo[5]); cmpswap(lo[3],lo[4]); cmpswap(lo[2],lo[3]); cmpswap(lo[1],lo[2]); cmpswap(lo[0],lo[1]); 
        int property = 0;
        for (int i = 10; i < 31; i += 3) {
            result[property++] = median3(nameBase[i], nameBase[i + 1], nameBase[i + 2]);
        }
        result[property] = 154 + lo[3] + lo[4] + lo[5] + lo[6];
        return result;
    }

    uint8_t nextByte() {
        p = (p + 1) & 0xFF;
        q = (q + static_cast<int>(value[p])) & 0xFF;
        std::swap(value[p], value[q]);
        return static_cast<uint8_t>(
            value[(static_cast<int>(value[p]) + static_cast<int>(value[q])) & 0xFF]);
    }

    int nextSkill() {
        const uint8_t high = nextByte();
        const uint8_t low = nextByte();
        return ((static_cast<int>(high) << 8) | low) % kSkillCount;
    }

    void calculateSkills() {
        for (int i = 0; i < kSkillCount; ++i) { skills[i] = i; frequencies[i] = 0; }
        p = 0; q = 0;
        int state = 0;
        for (int round = 0; round < 2; ++round) {
            for (int i = 0; i < kSkillCount; ++i) {
                state = (state + nextSkill() + skills[i]) % kSkillCount;
                std::swap(skills[state], skills[i]);
            }
        }
        int last = -1;
        for (int i = 0, j = 0; i < 64; i += 4, ++j) {
            const int minimum = std::min(
                std::min(nameBase[64 + i], nameBase[64 + i + 1]),
                std::min(nameBase[64 + i + 2], nameBase[64 + i + 3]));
            if (minimum > 10 && skills[j] < 35) {
                frequencies[j] = minimum - 10;
                if (skills[j] < 25) last = j;
            }
        }
        if (last != -1) frequencies[last] <<= 1;
        if (frequencies[14] && last != 14) {
            frequencies[14] += std::min(std::min(static_cast<int>(nameBase[60]),
                                static_cast<int>(nameBase[61])), frequencies[14]);
        }
        if (frequencies[15] && last != 15) {
            frequencies[15] += std::min(std::min(static_cast<int>(nameBase[62]),
                                static_cast<int>(nameBase[63])), frequencies[15]);
        }
    }
};

inline void ksaOne(Name& n) {
    ValT* v = n.value;
    const unsigned char* k = n.kb;
    for (int round = 0; round < 2; ++round) {
        int state = 0;
        for (int i = 0; i < kPermutationSize; ++i) {
            state = (state + k[i] + static_cast<int>(v[i])) & 0xFF;
            const ValT t = v[state]; v[state] = v[i]; v[i] = t;
        }
    }
}

template <int L, int I>
struct KsaLane {
    static inline void step(Name (&ns)[L], uint8_t* st, int i) {
        ValT* v = ns[I].value;
        const uint8_t s = static_cast<uint8_t>(st[I] + ns[I].kb[i] + v[i]);
        const ValT t = v[s]; v[s] = v[i]; v[i] = t;
        st[I] = s;
        KsaLane<L, I + 1>::step(ns, st, i);
    }
};
template <int L> struct KsaLane<L, L> {
    static inline void step(Name (&)[L], uint8_t*, int) {}
};
template <int L>
inline void ksaMulti(Name (&ns)[L]) {
    for (int round = 0; round < 2; ++round) {
        uint8_t st[L] = {};
        for (int i = 0; i < kPermutationSize; ++i) KsaLane<L, 0>::step(ns, st, i);
    }
}

std::vector<double> loadModel(const std::string_view path) {
    std::ifstream input{std::string(path)};
    if (!input) throw std::runtime_error("无法打开模型文件: " + std::string(path));
    const std::string content((std::istreambuf_iterator<char>(input)),
                              std::istreambuf_iterator<char>());
    const size_t left = content.find('[');
    const size_t right = content.rfind(']');
    if (left == std::string::npos || right == std::string::npos || right <= left) {
        throw std::runtime_error("模型文件不是有效数组: " + std::string(path));
    }
    const char* cursor = content.data() + left + 1;
    const char* end = content.data() + right;
    std::vector<double> values;
    values.reserve(kModelSize);
    while (cursor < end) {
        if ((*cursor >= '0' && *cursor <= '9') || *cursor == '-' ||
            *cursor == '+' || *cursor == '.') {
            char* next = nullptr;
            const double v = std::strtod(cursor, &next);
            if (next == cursor || !std::isfinite(v)) {
                throw std::runtime_error("模型包含无效系数: " + std::string(path));
            }
            values.push_back(v);
            cursor = next;
        } else { ++cursor; }
    }
    if (values.size() != kModelSize) {
        throw std::runtime_error("模型系数数量错误: " + std::string(path));
    }
    return values;
}

Models loadModels() {
    Models models;
    for (size_t i = 0; i < kModelFiles.size(); ++i) {
        const auto values = loadModel(kModelFiles[i]);
        std::copy(values.begin(), values.end(), models.scores[i].begin());
    }
    const auto cqd3 = loadModel("NrD/cqd3");
    std::copy(cqd3.begin(), cqd3.end(), models.cqd3.begin());
    for (size_t i = 0; i < kNewModelFiles.size(); ++i) {
        const auto values = loadModel(kNewModelFiles[i]);
        std::copy(values.begin(), values.end(), models.newScores[i].begin());
    }
    for (size_t k = 0; k < kModelSize; ++k) {
        for (size_t s = 0; s < 5; ++s) models.coefByTerm[k][s] = models.scores[s][k];
        for (size_t s = 0; s < 5; ++s) models.coefByTerm[k][5 + s] = models.newScores[s][k];
        models.coefByTerm[k][10] = models.cqd3[k];
    }
    return models;
}

int jsRoundToInt32(const double score) {
    const double rounded = std::trunc(score + 0.5);
    if (rounded < std::numeric_limits<int32_t>::min() ||
        rounded > std::numeric_limits<int32_t>::max()) {
        throw std::runtime_error("评分超出网页整数范围");
    }
    return static_cast<int>(rounded);
}

// 1124 项特征：常数项 + 46 个线性项 + 二次项（沿用原有跳过规则）
Model buildTerms(const Features& x) {
    Model terms{};
    terms[0] = 1.0;
    size_t index = 1;
    for (const double feature : x) terms[index++] = feature;
    for (int i = 0; i < kFeatureCount; ++i) {
        for (int j = i; j < kFeatureCount; ++j) {
            if ((i == 26 && (j == 37 || j == 45)) ||
                (i == 42 && j == 44) || (i == 44 && j == 44)) continue;
            terms[index++] = x[i] * x[j];
        }
    }
    if (index != kModelSize) throw std::runtime_error("模型特征数量与网页算法不一致");
    return terms;
}

Candidate evaluateLoaded(Name& name, Name& shadow, const char* fb, const Models& models,
                         const double e8Threshold) {
    const int len = name.len;
    const auto props = name.properties();
    const double hp = props[7];
    int sum = 0;
    for (int i = 0; i < 7; ++i) sum += props[i] + 36;

    Candidate candidate;
    candidate.e8 = hp * 0.3333333333333333 + sum;
    if (hp + 3 * sum < e8Threshold * 3) return candidate;  // 门控未过：10 项评分均为 0

    name.extract(kNameBaseSize);
    name.calculateSkills();

    // ---- 原有 4 评分族的特征向量（SCoption=3 / SPnew-1）----
    Features x{};
    x[0] = hp;
    for (int i = 0; i < 7; ++i) x[i + 1] = props[i] + 36.0;

    double zd = 1.0;
    double kill = 1.0;
    for (int k = 0; k < 16; ++k) {
        const int skill = name.skills[k];
        const int frequency = name.frequencies[k];
        if (skill >= 35 || frequency == 0) continue;
        const double f = frequency;
        if (skill == 9 || skill == 16) { x[skill + 8] = zd * f; zd *= 1.0 - f * 0.00234375; }
        else if (skill == 18) { x[skill + 8] = zd * f; zd *= 1.0 - f * 0.002734375; }
        else if (skill == 19 || skill == 23) { x[skill + 8] = zd * f; zd *= 1.0 - f * 0.0046875; }
        else if (skill == 20 || skill == 22) { x[skill + 8] = zd * f; zd *= 1.0 - f * 0.00546875; }
        else if (skill < 25) { x[skill + 8] = zd * f; zd *= 1.0 - f * 0.0078125; }
        else if (skill == 31 || skill == 32) { x[skill + 8] = kill * f; kill *= 1.0 - f * 0.0078125; }
        else { x[skill + 8] = f; }
    }

    if (x[37] <= 70.0) x[37] = x[37] * x[37] / 70.0;
    else x[37] = x[37] * 2.0 - 70.0;

    // ---- SPnew-2（SCoption=4）的独立特征向量 ----
    Features xn{};
    xn[0] = hp;
    for (int i = 0; i < 7; ++i) xn[i + 1] = props[i] + 36.0;
    double zdN = 1.0;
    double killN = 1.0;
    for (int k = 0; k < 16; ++k) {
        const int skill = name.skills[k];
        const int frequency = name.frequencies[k];
        if (skill >= 35 || frequency == 0) continue;  // 沿用 fast 版的跳过规则
        const double f = frequency;
        if (skill < 25) {
            xn[skill + 8] = zdN * f;
            zdN *= 1.0 - f * kSpNew2SkillPara[skill] / 128.0;
        } else if (skill == 31 || skill == 32) {
            const double fc = std::min(f, 64.0);       // 网页: if(freq>64) freq=64
            xn[skill + 8] = killN * fc;
            killN *= 1.0 - fc * 0.8 / 128.0;
        } else { xn[skill + 8] = f; }
    }
    if (xn[37] <= 60.0) xn[37] = xn[37] * xn[37] / 60.0;
    else xn[37] = xn[37] * 2.0 - 60.0;

    // shadow 只建一次表，两套特征各用自己的加权公式（shadow 建表复用）
    if (x[32] > 0.0 || xn[32] > 0.0) {
        char sbuf[kBufCap];
        std::memcpy(sbuf, fb, static_cast<size_t>(len));
        std::memcpy(sbuf + len, "?shadow", 8);
        shadow.load(sbuf, len + 7);
        const auto sp = shadow.properties();
        if (x[32] > 0.0) {
            const double shadowValue =
                sp[0] * 2.8 + sp[1] * 0.6 + sp[2] * 2.5 + sp[3] * 1.2 + sp[4] + sp[5] -
                1.2 * sp[6] + 0.8 * sp[7];
            x[43] = shadowValue * x[32] / 100.0;
        }
        if (xn[32] > 0.0) {
            const double shadowNew =
                sp[0] * 2.2 + sp[1] * 0.75 + sp[2] * 1.9 + sp[3] * 1.3 + sp[4] * 0.6 +
                sp[5] * 1.2 - sp[6] * 1.8 + sp[7];
            xn[43] = shadowNew * xn[32] / 100.0;
        }
    }
    if (x[42] > 0.0) x[44] = 1.0;
    if (x[37] > 0.0) { x[45] = x[26]; x[26] = 0.0; }
    if (xn[42] > 0.0) xn[44] = 1.0;
    if (xn[37] > 0.0) { xn[45] = xn[26]; xn[26] = 0.0; }

    const Model terms = buildTerms(x);
    const Model termsNew = buildTerms(xn);

    // 单次遍历特征项，交错推进 11 个累加器。
    // 每个通道的加法序列仍是 i=0..1123 严格递增，与逐模型点积逐位一致；
    // 未触发的新评分通道不累加（保持「未触发记 0」口径）。
    const bool needCqd3 = x[32] >= 30.0;
    const bool trigSCP = xn[29] > 24.0;
    const bool trigSFZSWC = xn[29] < 36.0;
    const bool trigSFS = xn[31] * 2.0 + xn[32] + 0.01 * xn[31] * xn[19] +
                         0.01 * xn[31] * xn[36] >= 50.0;
    std::array<double, 11> acc{};
    for (size_t i = 0; i < kModelSize; ++i) {
        const double t = terms[i];
        const double tn = termsNew[i];
        const auto& c = models.coefByTerm[i];
        acc[0] += c[0] * t;   // qp0  (x1)
        acc[1] += c[1] * t;   // qd0  (x1)
        acc[2] += c[2] * t;   // pp0  (x1)
        acc[3] += c[3] * t;   // pd0  (x1) 无前置门控
        acc[4] += c[4] * t;   // cqd0 (x1)
        if (needCqd3) acc[10] += c[10] * t;
        if (trigSCP) acc[5] += c[5] * tn;
        if (trigSFZSWC) { acc[6] += c[6] * tn; acc[7] += c[7] * tn; }
        if (trigSFS) acc[8] += c[8] * tn;
        acc[9] += c[9] * tn;
    }

    const double cqd = std::max(needCqd3 ? acc[10] : 0.0, acc[4]) * 100.0;
    candidate.scores[0] = jsRoundToInt32(acc[0]);
    candidate.scores[1] = jsRoundToInt32(acc[1]);
    candidate.scores[2] = jsRoundToInt32(acc[2]);
    candidate.scores[3] = jsRoundToInt32(acc[3] > 0.0 ? acc[3] : 0.0);  // SPD：C() 负夹 0 后 round
    candidate.scores[4] = jsRoundToInt32(cqd);
    candidate.scores[5] = trigSCP ? jsRoundToInt32(acc[5]) : 0;
    candidate.scores[6] = trigSFZSWC ? jsRoundToInt32(acc[6]) : 0;
    candidate.scores[7] = trigSFZSWC ? jsRoundToInt32(acc[7]) : 0;
    candidate.scores[8] = trigSFS ? jsRoundToInt32(acc[8]) : 0;
    candidate.scores[9] = jsRoundToInt32(acc[9]);
    return candidate;
}

long long parseInteger(const std::string_view text, const std::string_view option) {
    long long value = 0;
    const char* begin = text.data();
    const char* end = begin + text.size();
    const auto [position, error] = std::from_chars(begin, end, value);
    if (error != std::errc{} || position != end || text.empty() || value < 0) {
        throw std::runtime_error("参数 " + std::string(option) + " 必须是非负整数");
    }
    return value;
}

// 解析恰好 10 个逗号分隔的非负整数；项目数、空项、非法字符、越界都明确报错
std::array<int, 10> parseThresholdList(const std::string_view text,
                                       const std::string_view option) {
    std::array<int, 10> result{};
    size_t begin = 0;
    int count = 0;
    while (begin <= text.size()) {
        const size_t comma = text.find(',', begin);
        const size_t end = (comma == std::string_view::npos) ? text.size() : comma;
        const std::string_view part = text.substr(begin, end - begin);
        if (part.empty() || count >= 10)
            throw std::runtime_error("参数 " + std::string(option) +
                                    " 必须是恰好 10 个逗号分隔的非负整数");
        const long long value = parseInteger(part, option);
        if (value > std::numeric_limits<int>::max())
            throw std::runtime_error("参数 " + std::string(option) + " 的数值超出整数范围");
        result[count++] = static_cast<int>(value);
        if (comma == std::string_view::npos) break;
        begin = comma + 1;
    }
    if (count != 10)
        throw std::runtime_error("参数 " + std::string(option) +
                                " 必须是恰好 10 个逗号分隔的非负整数");
    return result;
}

// 解析非负有限数值（允许小数）；空串、NaN/Inf、越界都明确报错
double parseE8Threshold(const std::string_view text, const std::string_view option) {
    if (text.empty()) throw std::runtime_error("参数 " + std::string(option) + " 不能为空");
    const std::string value(text);
    char* next = nullptr;
    const double parsed = std::strtod(value.c_str(), &next);
    if (next != value.c_str() + value.size() || !std::isfinite(parsed) || parsed < 0.0)
        throw std::runtime_error("参数 " + std::string(option) + " 必须是非负有限数值");
    return parsed;
}

struct Options {
    long long start = 0;
    long long duration = 3600;
    std::string team{"HYWZ"};
    std::string prefix;
    std::string output;
    std::array<int, 10> scoreThresholds = kScoreThresholds;
    std::array<int, 10> highThresholds = kHighThresholds;
    double e8Threshold = kE8Threshold;
};

Options parseArguments(const int argc, char** argv) {
    Options options;
    for (int i = 1; i < argc; ++i) {
        const std::string_view argument(argv[i]);
        if (i + 1 >= argc) throw std::runtime_error("参数缺少值: " + std::string(argument));
        const std::string_view value(argv[++i]);
        if (argument == "--start") options.start = parseInteger(value, argument);
        else if (argument == "--duration") {
            options.duration = parseInteger(value, argument);
            if (options.duration <= 0) throw std::runtime_error("参数 --duration 必须是正整数秒");
        }
        else if (argument == "--team") {
            options.team = value;
            if (options.team.empty()) throw std::runtime_error("参数 --team 不能为空");
            if (options.team.size() >= static_cast<size_t>(kPermutationSize))
                throw std::runtime_error("参数 --team 过长");
        }
        else if (argument == "--prefix") {
            options.prefix = value;
            if (options.prefix.empty()) throw std::runtime_error("参数 --prefix 不能为空");
            if (options.prefix.back() == ' ')
                throw std::runtime_error("参数 --prefix 不能带末尾空格");
            if (options.prefix.size() > static_cast<size_t>(kMaxPrefixLen))
                throw std::runtime_error("参数 --prefix 过长（最大 " +
                                        std::to_string(kMaxPrefixLen) + " 字符）");
        }
        else if (argument == "--out") {
            options.output = value;
            if (options.output.empty()) throw std::runtime_error("参数 --out 不能为空");
        }
        else if (argument == "--score-thresholds")
            options.scoreThresholds = parseThresholdList(value, argument);
        else if (argument == "--high-thresholds")
            options.highThresholds = parseThresholdList(value, argument);
        else if (argument == "--e8-threshold")
            options.e8Threshold = parseE8Threshold(value, argument);
        else if (argument == "--end") {
            // 兼容参数：消费但不参与主逻辑（已改为按时间跑）
            std::cerr << "提示: --end 已忽略，扫描改为按 --duration 时间驱动\n";
        }
        else throw std::runtime_error("未知参数: " + std::string(argument));
    }
    if (options.output.empty()) throw std::runtime_error("必须提供 --out");
    if (options.prefix.empty()) throw std::runtime_error("必须提供 --prefix");
    return options;
}

// 每线程一份、完全无锁的局部统计；只在线程结束前归并一次，消除逐号码的 mutex 争用
struct LocalStats {
    double maxE8 = -std::numeric_limits<double>::infinity();
    std::vector<std::string> e8Names;
    std::array<int, 10> maxScores{};
    std::array<std::vector<std::string>, 10> scoreNames;  // 各 key 达到最高分的并列名字
    std::array<long long, 10> highCounts{};               // 各族高评分统计个数
    std::vector<std::string> qualifiedNames;
    long long hits = 0;
    LocalStats() { maxScores.fill(0); highCounts.fill(0); }
};

struct GlobalStats {
    std::mutex mutex;
    double maxE8 = -std::numeric_limits<double>::infinity();
    std::vector<std::string> e8Names;
    std::array<int, 10> maxScores{};
    std::array<std::vector<std::string>, 10> scoreNames;
    std::array<long long, 10> highCounts{};
    std::vector<std::string> qualifiedNames;
    long long totalHits = 0;
    GlobalStats() { maxScores.fill(0); highCounts.fill(0); }

    // 归并语义与逐号码加锁版完全一致：更高 E8 清空并列名单，相等追加；各评分取最大
    void merge(LocalStats&& local) {
        std::lock_guard<std::mutex> lock(mutex);
        totalHits += local.hits;
        for (int s = 0; s < 10; ++s) highCounts[s] += local.highCounts[s];
        if (local.maxE8 > maxE8) {
            maxE8 = local.maxE8;
            e8Names = std::move(local.e8Names);
        } else if (local.maxE8 == maxE8 && maxE8 != -std::numeric_limits<double>::infinity()) {
            e8Names.insert(e8Names.end(),
                           std::make_move_iterator(local.e8Names.begin()),
                           std::make_move_iterator(local.e8Names.end()));
        }
        for (int s = 0; s < 10; ++s) {
            if (local.maxScores[s] > maxScores[s]) {
                maxScores[s] = local.maxScores[s];
                scoreNames[s] = std::move(local.scoreNames[s]);
            } else if (local.maxScores[s] == maxScores[s] && local.maxScores[s] > 0) {
                scoreNames[s].insert(scoreNames[s].end(),
                                     std::make_move_iterator(local.scoreNames[s].begin()),
                                     std::make_move_iterator(local.scoreNames[s].end()));
            }
        }
        if (!local.qualifiedNames.empty()) {
            qualifiedNames.insert(qualifiedNames.end(),
                                  std::make_move_iterator(local.qualifiedNames.begin()),
                                  std::make_move_iterator(local.qualifiedNames.end()));
        }
    }
};

void run(const Options& options) {
    const Models models = loadModels();
    std::ofstream output(options.output, std::ios::out | std::ios::trunc);
    if (!output) throw std::runtime_error("无法创建结果文件: " + options.output);
    output.exceptions(std::ios::badbit | std::ios::failbit);

    GlobalStats stats;
    const std::array<int, 10>& scoreTh = options.scoreThresholds;
    const std::array<int, 10>& highTh = options.highThresholds;
    const double e8Th = options.e8Threshold;
    std::atomic<long long> nextStart{options.start};
    std::atomic<long long> processed{0};
    std::atomic<long long> hitsDone{0};   // 仅供进度日志（达标时才 fetch_add）
    std::atomic<long long> nextReport{5000000};
    std::atomic<long long> lastSpeed{0};   // 最后一条进度日志的速度（个/秒）
    std::atomic<bool> failed{false};
    std::mutex logMutex;
    std::mutex errorMutex;
    std::exception_ptr workerError;
    const auto started = std::chrono::steady_clock::now();
    const auto deadline = started + std::chrono::seconds(options.duration);

    std::cerr << "按时间扫描: 起始=" << options.start << ", 时长=" << options.duration
              << "s, 前缀=" << options.prefix << ", 战队=" << options.team
              << ", 线程=" << kThreadCount << ", 块大小=" << kBlockSize << '\n';

    const auto scan = [&]() {
        try {
            LocalStats local;             // 本线程独占，无锁
            Name name;
            name.buildTeam(options.team);
            Name shadow;
            const int kPre = static_cast<int>(options.prefix.size()) + 1;
            constexpr int kL = F3_LANES;
            Name grp[kL];
            char bufs[kL][kBufCap];
            for (int l = 0; l < kL; ++l) {
                std::memcpy(bufs[l], options.prefix.data(), options.prefix.size());
                bufs[l][options.prefix.size()] = ' ';
            }

            while (!failed.load()) {
                // 每完成一个 block 检查一次时间：到点不再取新 block；当前 block 一旦开始必跑完
                if (std::chrono::steady_clock::now() >= deadline) break;
                const long long blockStart = nextStart.fetch_add(kBlockSize);
                if (blockStart > std::numeric_limits<long long>::max() - kBlockSize) break;
                const long long blockEnd = blockStart + kBlockSize - 1;

                for (long long number = blockStart; number <= blockEnd; ) {
                    int lane = 0;
                    for (; lane < kL && number + lane <= blockEnd; ++lane) {
                        const long long num = number + lane;
                        char* buf = bufs[lane];
                        long long v = num;
                        char tmp[kNumDigits];
                        int tl = 0;
                        if (v == 0) tmp[tl++] = '0';
                        else { while (v > 0) { tmp[tl++] = static_cast<char>('0' + v % 10); v /= 10; } }
                        char* nd = buf + kPre;
                        for (int t = tl; t > 0; --t) *nd++ = tmp[t - 1];
                        grp[lane].num = num;
                        grp[lane].len = static_cast<int>(nd - buf);
                        grp[lane].beginLoad(buf, grp[lane].len);
                    }
                    ksaMulti<kL>(grp);
                    for (int l = 0; l < lane; ++l) {
                        grp[l].finishLoad();
                        const Candidate result = evaluateLoaded(grp[l], shadow, bufs[l], models, e8Th);
                        // 名字串只在真正需要记录时才构造（避免每候选一次 string 分配）
                        auto makeName = [&]() {
                            return std::string(bufs[l], grp[l].len) + "@" + options.team;
                        };
                        if (result.e8 > local.maxE8) {
                            local.maxE8 = result.e8;
                            local.e8Names.clear();
                            local.e8Names.push_back(makeName());
                        } else if (result.e8 == local.maxE8) {
                            local.e8Names.push_back(makeName());
                        }
                        for (int s = 0; s < 10; ++s) {
                            const int value = result.scores[s];
                            if (value > local.maxScores[s]) {
                                local.maxScores[s] = value;
                                local.scoreNames[s].clear();
                                if (value > 0) local.scoreNames[s].push_back(makeName());
                            } else if (value == local.maxScores[s] && value > 0) {
                                local.scoreNames[s].push_back(makeName());
                            }
                            if (value >= highTh[s]) ++local.highCounts[s];
                        }
                        bool qualified = result.e8 >= e8Th;
                        if (qualified) {
                            qualified = false;
                            for (int s = 0; s < 10; ++s) {
                                if (result.scores[s] >= scoreTh[s]) {
                                    qualified = true;
                                    break;
                                }
                            }
                        }
                        if (qualified) {
                            local.qualifiedNames.push_back(makeName());
                            ++local.hits;
                            hitsDone.fetch_add(1, std::memory_order_relaxed);
                        }
                    }
                    number += lane;
                }
                const long long count = blockEnd - blockStart + 1;
                const long long done = processed.fetch_add(count) + count;
                long long reportAt = nextReport.load();
                while (done >= reportAt) {
                    if (nextReport.compare_exchange_weak(reportAt, reportAt + 5000000)) {
                        const double elapsed = std::chrono::duration<double>(
                            std::chrono::steady_clock::now() - started).count();
                        std::lock_guard<std::mutex> lock(logMutex);
                        const long long speed = static_cast<long long>(done / elapsed);
                        lastSpeed.store(speed, std::memory_order_relaxed);
                        std::cerr << "进度: " << done << ", 达标: "
                                  << hitsDone.load(std::memory_order_relaxed)
                                  << ", 速度: " << speed << " 个/秒\n";
                        break;
                    }
                }
            }
            stats.merge(std::move(local));   // 每线程仅一次归并
        } catch (...) {
            failed.store(true);
            std::lock_guard<std::mutex> lock(errorMutex);
            if (!workerError) workerError = std::current_exception();
        }
    };

    std::vector<std::thread> workers;
    workers.reserve(kThreadCount);
    for (int i = 0; i < kThreadCount; ++i) workers.emplace_back(scan);
    for (auto& worker : workers) worker.join();
    if (workerError) std::rethrow_exception(workerError);

    // 局部输出：E8_MAX 值行 + 缩进 Name= 行、10 组 SCORE_MAX 同理、10 行 SCORE_CNT、达标纯名字行、SPEED
    {
        std::sort(stats.e8Names.begin(), stats.e8Names.end());
        stats.e8Names.erase(std::unique(stats.e8Names.begin(), stats.e8Names.end()), stats.e8Names.end());
        for (int s = 0; s < 10; ++s) {
            std::sort(stats.scoreNames[s].begin(), stats.scoreNames[s].end());
            stats.scoreNames[s].erase(std::unique(stats.scoreNames[s].begin(),
                                                  stats.scoreNames[s].end()),
                                      stats.scoreNames[s].end());
        }
        std::sort(stats.qualifiedNames.begin(), stats.qualifiedNames.end());
        stats.qualifiedNames.erase(std::unique(stats.qualifiedNames.begin(), stats.qualifiedNames.end()),
                                  stats.qualifiedNames.end());
        output << std::fixed << std::setprecision(2);
        const double e8 = std::isfinite(stats.maxE8) ? stats.maxE8 : 0.0;
        output << "E8_MAX=" << e8 << '\n';
        for (const auto& n : stats.e8Names) output << "    Name=" << n << '\n';
        for (int s = 0; s < 10; ++s) {
            output << "SCORE_MAX[" << kAllScoreLabels[s] << "]="
                   << static_cast<double>(stats.maxScores[s]) << '\n';
            for (const auto& n : stats.scoreNames[s]) output << "    Name=" << n << '\n';
        }
        // 高评分统计个数：10 行，publish 累和（不是取最大），不影响达标纯名字
        for (int s = 0; s < 10; ++s) {
            output << "SCORE_CNT[" << kAllScoreLabels[s] << ">=" << highTh[s]
                   << "]=" << stats.highCounts[s] << '\n';
        }
        for (const auto& n : stats.qualifiedNames) output << n << '\n';
        // 最后一条进度速度；不足 500 万号无进度行时用总平均速度兜底
        const double elapsed = std::chrono::duration<double>(
            std::chrono::steady_clock::now() - started).count();
        long long speed = lastSpeed.load(std::memory_order_relaxed);
        if (speed <= 0 && elapsed > 0.0)
            speed = static_cast<long long>(processed.load() / elapsed);
        output << "SPEED=" << speed << '\n';
    }
    output.close();
    std::cerr << "完成: 共检查 " << processed.load() << " 个，达标 "
              << stats.totalHits << " 个\n";
}

}  // namespace

int main(const int argc, char** argv) {
    try { run(parseArguments(argc, argv)); return 0; }
    catch (const std::exception& error) { std::cerr << "错误: " << error.what() << '\n'; return 1; }
}
