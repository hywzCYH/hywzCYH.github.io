// FiN.cpp  —  版本 1.0.0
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
//
// 编译: g++ -O3 -std=c++17 -pthread -Wall -Wextra -Wpedantic 'FiN.cpp' -o ForiOsNature_fast_3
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
#define F3_LANES 7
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
// 9 项达标阈值，按槽位（kModelFiles + kNewModelFiles 顺序）绑定：原有 4 项 + SPnew-2 五项
constexpr std::array<int, 9> kScoreThresholds{
    5400, 6200, 8000, 4000, 4100, 4200, 4100, 4000, 4100};
constexpr std::array<std::string_view, 4> kModelFiles{
    "NrD/qp0", "NrD/qd0", "NrD/pp0", "NrD/cqd0"};
// 9 个输出标签，与 kModelFiles / kNewModelFiles 的槽位一一对应：
//   槽0 Sqp <- NrD/qp0、槽1 Sqd <- NrD/qd0、槽2 Spp <- NrD/pp0、槽3 SCQD <- cqd0+cqd3
//   槽4 SCP <- cp0、槽5 SFZ(表单占位符 SFP) <- fp0、槽6 SWC <- wc0、
//   槽7 SFS(表单占位符 SRH) <- fs0、槽8 SPJ <- pj0
// 即「s** 标签对应去掉 s 的文件名」（SCQD 对应多个）；顺序取自 HtmlTools main.js
// soption==3 的 SQP/SQD/SPP/SCQD 与 soption==4 的 SCP/SFZ/SWC/SFS/SPJ 输出串。
// 注意：kScoreThresholds 按槽位绑定，与网页版 lim[0..4] 顺序一致，不随标签名变化。
constexpr std::array<std::string_view, 9> kAllScoreLabels{
    "SQP", "SQD", "SPP", "SCQD", "SCP", "SFZ", "SWC", "SFS", "SPJ"};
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
    std::array<Model, 4> scores{};       // 原有 4 评分族：qp0 / qd0 / pp0 / cqd0
    Model cqd3{};                        // SCQD 补充
    std::array<Model, 5> newScores{};    // SPnew-2：cp0 / fp0 / wc0 / fs0 / pj0
};

struct Candidate {
    double e8 = 0.0;
    std::array<int, 9> scores{};   // 0..3 原有 4 项；4..8 为 SPnew-2 五项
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
        auto lowest = std::array<int, 10>{};
        std::copy_n(nameBase, lowest.size(), lowest.begin());
        std::sort(lowest.begin(), lowest.end());
        int property = 0;
        for (int i = 10; i < 31; i += 3) {
            result[property++] = median3(nameBase[i], nameBase[i + 1], nameBase[i + 2]);
        }
        result[property] = 154 + lowest[3] + lowest[4] + lowest[5] + lowest[6];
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

template <int L>
inline void ksaMulti(Name (&ns)[L]) {
    int st[L];
    for (int l = 0; l < L; ++l) st[l] = 0;
    for (int round = 0; round < 2; ++round) {
        for (int l = 0; l < L; ++l) st[l] = 0;
        for (int i = 0; i < kPermutationSize; ++i) {
            for (int l = 0; l < L; ++l) {
                ValT* v = ns[l].value;
                int s = (st[l] + static_cast<int>(ns[l].kb[i]) + static_cast<int>(v[i])) & 0xFF;
                const ValT t = v[s]; v[s] = v[i]; v[i] = t;
                st[l] = s;
            }
        }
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

Candidate evaluateLoaded(Name& name, Name& shadow, const char* fb, const Models& models) {
    const int len = name.len;
    const auto props = name.properties();
    const double hp = props[7];
    int sum = 0;
    for (int i = 0; i < 7; ++i) sum += props[i] + 36;

    Candidate candidate;
    candidate.e8 = hp * 0.3333333333333333 + sum;
    if (hp + 3 * sum < kE8Threshold * 3) return candidate;  // 门控未过：9 项评分均为 0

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

    std::array<double, 4> rawScores{};
    for (size_t s = 0; s < rawScores.size(); ++s) {
        for (size_t i = 0; i < terms.size(); ++i) {
            rawScores[s] += models.scores[s][i] * terms[i];
        }
    }

    double cqd3 = 0.0;
    if (x[32] >= 30.0) {
        size_t coefficient = 0;
        cqd3 = models.cqd3[coefficient++];
        for (const double feature : x) cqd3 += models.cqd3[coefficient++] * feature;
        for (int i = 0; i < kFeatureCount; ++i) {
            for (int j = i; j < kFeatureCount; ++j) {
                if ((i == 26 && (j == 37 || j == 45)) ||
                    (i == 42 && j == 44) || (i == 44 && j == 44)) continue;
                cqd3 += models.cqd3[coefficient++] * (x[i] * x[j]);
            }
        }
        if (coefficient != kModelSize) throw std::runtime_error("SCQD 模型特征数量与网页算法不一致");
    }

    const double cqd = std::max(cqd3, rawScores[3]) * 100.0;
    candidate.scores[0] = jsRoundToInt32(rawScores[0]);
    candidate.scores[1] = jsRoundToInt32(rawScores[1]);
    candidate.scores[2] = jsRoundToInt32(rawScores[2]);
    candidate.scores[3] = jsRoundToInt32(cqd);

    // ---- SPnew-2 五项评分（触发条件与 main.js 的 soption==4 一致）----
    // SCP: xn[29]>24；SFZ/SWC: xn[29]<36；
    // SFS: 2*xn[31]+xn[32]+0.01*xn[31]*xn[19]+0.01*xn[31]*xn[36]>=50；SPJ: 无条件
    const auto dot = [&termsNew](const Model& m) {
        double v = 0.0;
        for (size_t i = 0; i < m.size(); ++i) v += m[i] * termsNew[i];
        return v;
    };
    if (xn[29] > 24.0) candidate.scores[4] = jsRoundToInt32(dot(models.newScores[0]));
    if (xn[29] < 36.0) {
        candidate.scores[5] = jsRoundToInt32(dot(models.newScores[1]));
        candidate.scores[6] = jsRoundToInt32(dot(models.newScores[2]));
    }
    if (xn[31] * 2.0 + xn[32] + 0.01 * xn[31] * xn[19] + 0.01 * xn[31] * xn[36] >= 50.0)
        candidate.scores[7] = jsRoundToInt32(dot(models.newScores[3]));
    candidate.scores[8] = jsRoundToInt32(dot(models.newScores[4]));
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

struct Options {
    long long start = 0;
    long long duration = 3600;
    std::string team{"limit3220"};
    std::string prefix;
    std::string output;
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
    std::array<int, 9> maxScores{};
    std::vector<std::string> qualifiedNames;
    long long hits = 0;
    LocalStats() { maxScores.fill(std::numeric_limits<int>::min()); }
};

struct GlobalStats {
    std::mutex mutex;
    double maxE8 = -std::numeric_limits<double>::infinity();
    std::vector<std::string> e8Names;
    std::array<int, 9> maxScores{};
    std::vector<std::string> qualifiedNames;
    long long totalHits = 0;
    GlobalStats() { maxScores.fill(std::numeric_limits<int>::min()); }

    // 归并语义与逐号码加锁版完全一致：更高 E8 清空并列名单，相等追加；各评分取最大
    void merge(LocalStats&& local) {
        std::lock_guard<std::mutex> lock(mutex);
        totalHits += local.hits;
        if (local.maxE8 > maxE8) {
            maxE8 = local.maxE8;
            e8Names = std::move(local.e8Names);
        } else if (local.maxE8 == maxE8 && maxE8 != -std::numeric_limits<double>::infinity()) {
            e8Names.insert(e8Names.end(),
                           std::make_move_iterator(local.e8Names.begin()),
                           std::make_move_iterator(local.e8Names.end()));
        }
        for (int s = 0; s < 9; ++s) {
            if (local.maxScores[s] > maxScores[s]) maxScores[s] = local.maxScores[s];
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
    std::atomic<long long> nextStart{options.start};
    std::atomic<long long> processed{0};
    std::atomic<long long> hitsDone{0};   // 仅供进度日志（达标时才 fetch_add）
    std::atomic<long long> nextReport{5000000};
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
                        const Candidate result = evaluateLoaded(grp[l], shadow, bufs[l], models);
                        if (result.e8 > local.maxE8) {
                            local.maxE8 = result.e8;
                            local.e8Names.clear();
                            local.e8Names.push_back(std::string(bufs[l], grp[l].len) +
                                                    "@" + options.team);
                        } else if (result.e8 == local.maxE8) {
                            local.e8Names.push_back(std::string(bufs[l], grp[l].len) +
                                                    "@" + options.team);
                        }
                        for (int s = 0; s < 9; ++s) {
                            if (result.scores[s] > local.maxScores[s])
                                local.maxScores[s] = result.scores[s];
                        }
                        bool qualified = result.e8 >= kE8Threshold;
                        if (qualified) {
                            qualified = false;
                            for (int s = 0; s < 9; ++s) {
                                if (result.scores[s] >= kScoreThresholds[s]) {
                                    qualified = true;
                                    break;
                                }
                            }
                        }
                        if (qualified) {
                            local.qualifiedNames.push_back(std::string(bufs[l], grp[l].len) +
                                                           "@" + options.team);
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
                        std::cerr << "进度: " << done << ", 达标: "
                                  << hitsDone.load(std::memory_order_relaxed)
                                  << ", 速度: " << static_cast<long long>(done / elapsed)
                                  << " 个/秒\n";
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

    // 局部输出：E8_MAX 行、9 行 SCORE_MAX、达标纯名字行
    {
        std::sort(stats.e8Names.begin(), stats.e8Names.end());
        stats.e8Names.erase(std::unique(stats.e8Names.begin(), stats.e8Names.end()), stats.e8Names.end());
        std::sort(stats.qualifiedNames.begin(), stats.qualifiedNames.end());
        stats.qualifiedNames.erase(std::unique(stats.qualifiedNames.begin(), stats.qualifiedNames.end()),
                                  stats.qualifiedNames.end());
        output << std::fixed << std::setprecision(2);
        for (const auto& n : stats.e8Names) output << "E8_MAX=" << stats.maxE8 << '\t' << n << '\n';
        for (int s = 0; s < 9; ++s) {
            output << "SCORE_MAX[" << kAllScoreLabels[s] << "]="
                   << static_cast<double>(stats.maxScores[s]) << '\n';
        }
        for (const auto& n : stats.qualifiedNames) output << n << '\n';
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
