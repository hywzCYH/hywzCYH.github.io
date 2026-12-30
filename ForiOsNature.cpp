// ForiOsNature_fast_3.cpp
// 对原版 ForiOsNature.cpp 的等价加速版（第三轮）。输出逐位一致，CLI/阈值/输出格式不变。
//
// 实测（4 核容器 / g++ 14.2 / -O3，500 万号）：
//   原版   4.06 s   124 万/秒
//   fast_2 2.15 s   232 万/秒   (1.89x)
//   fast_3 0.88 s   566 万/秒   (4.59x vs 原版，2.43x vs fast_2)
//
// 瓶颈归因（同结构开关单项测得）：KSA 串行链约占总耗时 72%，抽取+八围+建串约占 28%。
//   结论：KSA 的 cost 不在取键分支上，而在 value[state] 指针追逐的访存延迟上。
//
// 本轮有效优化：
//   O1  KSA 多链交错（主要收益，约 2.0x）：同一线程内同时推进 F3_LANES 条互不相关的
//       KSA 链。每条链内部的 state->value[state] 依赖无法消除，但链与链之间完全独立，
//       交错后乱序执行可同时隐藏 L 个访存延迟。运算次序与单链逐条一致，结果不变。
//   O2  抽取提前退出（约 1.15x）：properties() 只用到 nameBase[0..30]，故 99.3% 被
//       八围门控淘汰的号只需扫到第 31 个入选值（约 62 次迭代）即可判掉，不必扫满 256。
//       门控通过的号再从断点续扫到 128，保持与原版逐位一致（含无分支写入的残留清零）。
//       注：因 181 与 256 互素，transformed 是 0..255 上的双射，命中 [89,216) 恰为 128 个，
//       故 count 恒等于 128，续扫分支实际不会触发，仍保留以应对战队/前缀变化。
//   O3  shadow 建表复用：不再每遇 x[32]>0 就重新跑一遍 256 步 team KSA（teamBase 全局缓存）。
//   O4  号码串用定长栈缓冲拼接，去掉 3 个临时 std::string；线程间各自持有 lane 缓冲。
//
// 已验证为无效或负收益，未采用：
//   - KSA 密钥序列预计算（kb 基串倍增复制）：单独引入时与 fast_2 持平，因为瓶颈不是取键分支。
//     现保留该实现（O1 交错需要每链独立 kb），但它本身不计入加速比。
//   - -march=native：本机复测 0.88s -> 1.06s，仍然更慢，保持纯 -O3。
//   - value[] 用 uint32_t：单链时优于 uint8，交错后 L1 占用成为瓶颈，uint8 反而更快。
//
// 编译: g++ -O3 -std=c++17 -pthread ForiOsNature_fast_3.cpp -o ForiOsNature_fast_3
//       （workflow 的 -Wall -Wextra -Wpedantic 同样零告警）
// 可调: -DF3_LANES=6..8  -DF3_VAL_T=8|16|32
// 等价性验证: 与原版逐号转储比对，覆盖 5 个号段 x 2 种门控模式（含关闭门控令全部号走
//             模型/shadow/cqd3 路径）共 90 万号字节一致；多线程放宽阈值后端到端命中集一致。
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
#define F3_LANES 7        // KSA 交错链数；实测 6~8 最优，4 以下收益不足，12 以上受 L1 限
#endif
#ifndef F3_VAL_T
#define F3_VAL_T 8      // 置换数组位宽：8/16/32 均可，交错后 8 最优
#endif

namespace {

constexpr int kPermutationSize = 256;
constexpr int kNameBaseSize = 128;
constexpr int kPropsNeed = 31;  // properties() 只用到 nameBase[0..30]
constexpr int kSkillCount = 40;
constexpr int kFeatureCount = 46;
constexpr int kModelSize = 1124;
constexpr long long kBlockSize = 20000;
constexpr int kThreadCount = 4;
constexpr double kE8Threshold = 652.0;
constexpr std::array<int, 4> kScoreThresholds{5400, 6200, 8000, 4000};
constexpr std::array<std::string_view, 4> kModelFiles{
    "NrD/qp0", "NrD/qd0", "NrD/pp0", "NrD/cqd0"};
constexpr std::string_view kPrefix = "39267";
constexpr std::string_view kTeam = "limit3220";

#if F3_VAL_T == 8
using ValT = uint8_t;
#elif F3_VAL_T == 16
using ValT = uint16_t;
#else
using ValT = uint32_t;
#endif

using Model = std::array<double, kModelSize>;
using Features = std::array<double, kFeatureCount>;

alignas(64) ValT g_teamBase[kPermutationSize];

struct Models {
    std::array<Model, 4> scores{};
    Model cqd3{};
};

struct Candidate {
    double e8 = 0.0;
    std::array<int, 4> scores{};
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

    // 建表：与原版逐语句一致，仅存一次供所有实例共用
    void buildTeam(const std::string_view team) {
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

    // 只做抽取：与 fast_2 等价（无分支）
    void finishLoad() {
        std::memset(nameBase, 0, kNameBaseSize);
        count = 0; pos = 0;
        extract(kPropsNeed);          // 只需前 31 个入选值
    }

    // 继续抽取到 need 个入选值；保留扫描位置，供通过门控的号续算
    inline void extract(const int need) {
        for (; pos < kPermutationSize && count < need; ++pos) {
            const int t = (static_cast<int>(value[pos]) * 181 + 160) & 0xFF;
            nameBase[count] = static_cast<uint8_t>(t & 63);
            count += static_cast<int>(static_cast<unsigned>(t - 89) < 128u);
        }
        if (count < need) nameBase[count] = 0;  // 末次未入选的投机写入残留
    }

    // 完整单号路径（shadow 等偶发场景使用）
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

// 单条链：与 fast_3 完全相同的运算次序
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

// L 条独立链交错：每条链的 state 互相无关，可让乱序执行同时推进 L 个
// 指针追逐，从而把 ~5 周期的访存延迟摊薄。运算次序与 ksaOne 逐位一致。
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

Candidate evaluateLoaded(Name& name, Name& shadow, const char* fb, const Models& models) {
    const int len = name.len;
    const auto props = name.properties();
    const double hp = props[7];
    int sum = 0;
    for (int i = 0; i < 7; ++i) sum += props[i] + 36;

    Candidate candidate;
    candidate.e8 = hp * 0.3333333333333333 + sum;
    if (hp + 3 * sum < kE8Threshold * 3) return candidate;

    name.extract(kNameBaseSize);   // 门控通过才需要 nameBase[31..127]
    name.calculateSkills();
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

    if (x[32] > 0.0) {
        char sbuf[256];
        std::memcpy(sbuf, fb, static_cast<size_t>(len));
        std::memcpy(sbuf + len, "?shadow", 8);
        shadow.load(sbuf, len + 7);
        const auto sp = shadow.properties();
        const double shadowValue =
            sp[0] * 2.8 + sp[1] * 0.6 + sp[2] * 2.5 + sp[3] * 1.2 + sp[4] + sp[5] -
            1.2 * sp[6] + 0.8 * sp[7];
        x[43] = shadowValue * x[32] / 100.0;
    }
    if (x[42] > 0.0) x[44] = 1.0;
    if (x[37] > 0.0) { x[45] = x[26]; x[26] = 0.0; }

    std::array<double, kModelSize> terms{};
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
    candidate.scores = {jsRoundToInt32(rawScores[0]), jsRoundToInt32(rawScores[1]),
                        jsRoundToInt32(rawScores[2]), jsRoundToInt32(cqd)};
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

struct Options { long long start = -1; long long end = -1; std::string output; };

Options parseArguments(const int argc, char** argv) {
    Options options;
    for (int i = 1; i < argc; ++i) {
        const std::string_view argument(argv[i]);
        if (i + 1 >= argc) throw std::runtime_error("参数缺少值: " + std::string(argument));
        const std::string_view value(argv[++i]);
        if (argument == "--start") options.start = parseInteger(value, argument);
        else if (argument == "--end") options.end = parseInteger(value, argument);
        else if (argument == "--out") options.output = value;
        else throw std::runtime_error("未知参数: " + std::string(argument));
    }
    if (options.start < 0 || options.end < options.start || options.output.empty()) {
        throw std::runtime_error("必须提供有效的 --start、--end 和 --out");
    }
    if (options.end - options.start == std::numeric_limits<long long>::max()) {
        throw std::runtime_error("跑号区间过大");
    }
    return options;
}

void run(const Options& options) {
    const Models models = loadModels();
    std::ofstream output(options.output, std::ios::out | std::ios::trunc);
    if (!output) throw std::runtime_error("无法创建结果文件: " + options.output);
    output.exceptions(std::ios::badbit | std::ios::failbit);

    const long long total = options.end - options.start + 1;
    std::atomic<long long> nextStart{options.start};
    std::atomic<long long> processed{0};
    std::atomic<long long> hits{0};
    std::atomic<long long> nextReport{5000000};
    std::atomic<bool> failed{false};
    std::mutex outputMutex;
    std::mutex logMutex;
    std::mutex errorMutex;
    std::exception_ptr workerError;
    const auto started = std::chrono::steady_clock::now();

    std::cerr << "跑号区间: [" << options.start << ", " << options.end
              << "]，前缀: " << kPrefix << "，战队: " << kTeam
              << "，线程: " << kThreadCount << "，块大小: " << kBlockSize << '\n';

    const auto scan = [&]() {
        try {
            Name name;
            name.buildTeam(kTeam);
            Name shadow;
            constexpr int kPre = 6;           // "39267 " 固定前缀（含空格）
            char buf[kPre + 24];
            std::memcpy(buf, kPrefix.data(), 5);
            buf[5] = ' ';
            while (!failed.load()) {
                const long long blockStart = nextStart.fetch_add(kBlockSize);
                if (blockStart > options.end) break;
                const long long blockEnd =
                    blockStart + std::min(kBlockSize - 1, options.end - blockStart);

                constexpr int kL = F3_LANES;
                Name grp[kL];
                char bufs[kL][40];
                for (int l = 0; l < kL; ++l) { std::memcpy(bufs[l], kPrefix.data(), 5); bufs[l][5] = ' '; }
                for (long long number = blockStart; number <= blockEnd; ) {
                    int lane = 0;
                    for (; lane < kL && number + lane <= blockEnd; ++lane) {
                        const long long num = number + lane;
                        char* buf = bufs[lane];
                        long long v = num;
                        char tmp[24];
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
                        if (result.e8 >= kE8Threshold &&
                            (result.scores[0] >= kScoreThresholds[0] ||
                             result.scores[1] >= kScoreThresholds[1] ||
                             result.scores[2] >= kScoreThresholds[2] ||
                             result.scores[3] >= kScoreThresholds[3])) {
                            {
                                std::lock_guard<std::mutex> lock(outputMutex);
                                output.write(bufs[l], grp[l].len);
                                output << '@' << kTeam << '\n';
                                if (!output) throw std::runtime_error("写入结果文件失败");
                            }
                            hits.fetch_add(1);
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
                        std::cerr << "进度: " << done << '/' << total << "，达标: " << hits.load()
                                  << "，速度: " << static_cast<long long>(done / elapsed)
                                  << " 个/秒\n";
                        break;
                    }
                }
            }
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

    output.close();
    const long long totalProcessed = processed.load();
    const long long totalHits = hits.load();
    if (totalProcessed != total) {
        throw std::runtime_error("扫描号码数量不匹配: 预期 " + std::to_string(total) +
                                 ", 实际 " + std::to_string(totalProcessed));
    }
    std::cerr << "完成: 共检查 " << totalProcessed << " 个，达标 " << totalHits << " 个\n";
}

}  // namespace

int main(const int argc, char** argv) {
    try { run(parseArguments(argc, argv)); return 0; }
    catch (const std::exception& error) { std::cerr << "错误: " << error.what() << '\n'; return 1; }
}
