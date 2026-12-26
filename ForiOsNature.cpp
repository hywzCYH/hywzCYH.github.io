#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdint>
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

namespace {

constexpr int kPermutationSize = 256;
constexpr int kNameBaseSize = 128;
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

using Model = std::array<double, kModelSize>;
using Features = std::array<double, kFeatureCount>;

struct Models {
    std::array<Model, 4> scores{};
    Model cqd3{};
};

struct Candidate {
    double e8 = 0.0;
    std::array<int, 4> scores{};
};

struct Name {
    std::array<uint8_t, kPermutationSize> teamBase{};
    std::array<uint8_t, kPermutationSize> value{};
    std::array<uint8_t, kNameBaseSize> nameBase{};
    std::array<int, kSkillCount> skills{};
    std::array<int, kSkillCount> frequencies{};
    int p = 0;
    int q = 0;

    explicit Name(const std::string_view team) {
        std::array<int, kPermutationSize> teamBytes{};
        for (size_t i = 0; i < team.size(); ++i) {
            teamBytes[i] = static_cast<unsigned char>(team[i]) - 256;
        }

        const int teamLength = static_cast<int>(team.size()) + 1;
        int state = 0;
        for (int i = 0; i < kPermutationSize; ++i) {
            teamBase[i] = static_cast<uint8_t>(i);
        }
        for (int i = 0; i < kPermutationSize; ++i) {
            if (i % teamLength != 0) {
                state += teamBytes[i % teamLength - 1];
            }
            state += teamBase[i];
            state = ((state % kPermutationSize) + kPermutationSize) % kPermutationSize;
            std::swap(teamBase[state], teamBase[i]);
        }
    }

    void load(const std::string& fullName) {
        value = teamBase;
        const int nameLength = static_cast<int>(fullName.size()) + 1;
        int state = 0;
        for (int round = 0; round < 2; ++round) {
            state = 0;
            for (int i = 0; i < kPermutationSize; ++i) {
                if (i % nameLength != 0) {
                    state += static_cast<unsigned char>(fullName[i % nameLength - 1]);
                }
                state += value[i];
                state = ((state % kPermutationSize) + kPermutationSize) % kPermutationSize;
                std::swap(value[state], value[i]);
            }
        }

        nameBase.fill(0);
        int count = 0;
        for (int i = 0; i < kPermutationSize; ++i) {
            const int transformed = (static_cast<int>(value[i]) * 181 + 160) & 0xFF;
            if (transformed >= 89 && transformed < 217 && count < kNameBaseSize) {
                nameBase[count++] = static_cast<uint8_t>(transformed & 63);
            }
        }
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
        std::copy_n(nameBase.begin(), lowest.size(), lowest.begin());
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
        q = (q + value[p]) & 0xFF;
        std::swap(value[p], value[q]);
        return value[(value[p] + value[q]) & 0xFF];
    }

    int nextSkill() {
        const uint8_t high = nextByte();
        const uint8_t low = nextByte();
        return ((static_cast<int>(high) << 8) | low) % kSkillCount;
    }

    void calculateSkills() {
        for (int i = 0; i < kSkillCount; ++i) {
            skills[i] = i;
            frequencies[i] = 0;
        }

        p = 0;
        q = 0;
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
            frequencies[14] += std::min(
                std::min(static_cast<int>(nameBase[60]), static_cast<int>(nameBase[61])),
                frequencies[14]);
        }
        if (frequencies[15] && last != 15) {
            frequencies[15] += std::min(
                std::min(static_cast<int>(nameBase[62]), static_cast<int>(nameBase[63])),
                frequencies[15]);
        }
    }
};

std::vector<double> loadModel(const std::string_view path) {
    std::ifstream input{std::string(path)};
    if (!input) {
        throw std::runtime_error("无法打开模型文件: " + std::string(path));
    }

    const std::string content(
        (std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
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
            const double value = std::strtod(cursor, &next);
            if (next == cursor || !std::isfinite(value)) {
                throw std::runtime_error("模型包含无效系数: " + std::string(path));
            }
            values.push_back(value);
            cursor = next;
        } else {
            ++cursor;
        }
    }
    if (values.size() != kModelSize) {
        throw std::runtime_error(
            "模型系数数量错误: " + std::string(path) + " (预期 " +
            std::to_string(kModelSize) + ", 实际 " + std::to_string(values.size()) + ")");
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

Candidate evaluate(Name& name, const std::string& fullName, const Models& models) {
    name.load(fullName);
    const auto props = name.properties();
    const double hp = props[7];
    int sum = 0;
    for (int i = 0; i < 7; ++i) sum += props[i] + 36;

    Candidate candidate;
    candidate.e8 = hp * 0.3333333333333333 + sum;
    if (hp + 3 * sum < kE8Threshold * 3) return candidate;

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
        if (skill == 9 || skill == 16) {
            x[skill + 8] = zd * f;
            zd *= 1.0 - f * 0.00234375;
        } else if (skill == 18) {
            x[skill + 8] = zd * f;
            zd *= 1.0 - f * 0.002734375;
        } else if (skill == 19 || skill == 23) {
            x[skill + 8] = zd * f;
            zd *= 1.0 - f * 0.0046875;
        } else if (skill == 20 || skill == 22) {
            x[skill + 8] = zd * f;
            zd *= 1.0 - f * 0.00546875;
        } else if (skill < 25) {
            x[skill + 8] = zd * f;
            zd *= 1.0 - f * 0.0078125;
        } else if (skill == 31 || skill == 32) {
            x[skill + 8] = kill * f;
            kill *= 1.0 - f * 0.0078125;
        } else {
            x[skill + 8] = f;
        }
    }

    if (x[37] <= 70.0) {
        x[37] = x[37] * x[37] / 70.0;
    } else {
        x[37] = x[37] * 2.0 - 70.0;
    }

    if (x[32] > 0.0) {
        Name shadow(kTeam);
        shadow.load(fullName + "?shadow");
        const auto shadowProps = shadow.properties();
        const double shadowValue =
            shadowProps[0] * 2.8 + shadowProps[1] * 0.6 + shadowProps[2] * 2.5 +
            shadowProps[3] * 1.2 + shadowProps[4] + shadowProps[5] -
            1.2 * shadowProps[6] + 0.8 * shadowProps[7];
        x[43] = shadowValue * x[32] / 100.0;
    }
    if (x[42] > 0.0) x[44] = 1.0;
    if (x[37] > 0.0) {
        x[45] = x[26];
        x[26] = 0.0;
    }

    std::array<double, kModelSize> terms{};
    terms[0] = 1.0;
    size_t index = 1;
    for (const double feature : x) terms[index++] = feature;
    for (int i = 0; i < kFeatureCount; ++i) {
        for (int j = i; j < kFeatureCount; ++j) {
            if ((i == 26 && (j == 37 || j == 45)) ||
                (i == 42 && j == 44) || (i == 44 && j == 44)) {
                continue;
            }
            terms[index++] = x[i] * x[j];
        }
    }
    if (index != kModelSize) {
        throw std::runtime_error("模型特征数量与网页算法不一致");
    }

    std::array<double, 4> rawScores{};
    for (size_t score = 0; score < rawScores.size(); ++score) {
        for (size_t i = 0; i < terms.size(); ++i) {
            rawScores[score] += models.scores[score][i] * terms[i];
        }
    }

    double cqd3 = 0.0;
    if (x[32] >= 30.0) {
        size_t coefficient = 0;
        cqd3 = models.cqd3[coefficient++];
        for (const double feature : x) {
            cqd3 += models.cqd3[coefficient++] * feature;
        }
        for (int i = 0; i < kFeatureCount; ++i) {
            for (int j = i; j < kFeatureCount; ++j) {
                if ((i == 26 && (j == 37 || j == 45)) ||
                    (i == 42 && j == 44) || (i == 44 && j == 44)) {
                    continue;
                }
                cqd3 += models.cqd3[coefficient++] * (x[i] * x[j]);
            }
        }
        if (coefficient != kModelSize) {
            throw std::runtime_error("SCQD 模型特征数量与网页算法不一致");
        }
    }

    const double cqd = std::max(cqd3, rawScores[3]) * 100.0;
    candidate.scores = {
        jsRoundToInt32(rawScores[0]), jsRoundToInt32(rawScores[1]),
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

struct Options {
    long long start = -1;
    long long end = -1;
    std::string output;
};

Options parseArguments(const int argc, char** argv) {
    Options options;
    for (int i = 1; i < argc; ++i) {
        const std::string_view argument(argv[i]);
        if (i + 1 >= argc) {
            throw std::runtime_error("参数缺少值: " + std::string(argument));
        }
        const std::string_view value(argv[++i]);
        if (argument == "--start") {
            options.start = parseInteger(value, argument);
        } else if (argument == "--end") {
            options.end = parseInteger(value, argument);
        } else if (argument == "--out") {
            options.output = value;
        } else {
            throw std::runtime_error("未知参数: " + std::string(argument));
        }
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
    if (!output) {
        throw std::runtime_error("无法创建结果文件: " + options.output);
    }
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
            Name name(kTeam);
            while (!failed.load()) {
                const long long blockStart = nextStart.fetch_add(kBlockSize);
                if (blockStart > options.end) break;
                const long long remaining = options.end - blockStart;
                const long long blockEnd =
                    blockStart + std::min(kBlockSize - 1, remaining);

                for (long long number = blockStart; number <= blockEnd; ++number) {
                    const std::string fullName =
                        std::string(kPrefix) + " " + std::to_string(number);
                    const Candidate result = evaluate(name, fullName, models);
                    if (result.e8 >= kE8Threshold &&
                        (result.scores[0] >= kScoreThresholds[0] ||
                         result.scores[1] >= kScoreThresholds[1] ||
                         result.scores[2] >= kScoreThresholds[2] ||
                         result.scores[3] >= kScoreThresholds[3])) {
                        {
                            std::lock_guard<std::mutex> lock(outputMutex);
                            output << fullName << '@' << kTeam << '\n';
                            if (!output) {
                                throw std::runtime_error("写入结果文件失败");
                            }
                        }
                        hits.fetch_add(1);
                    }
                }

                const long long count = blockEnd - blockStart + 1;
                const long long done = processed.fetch_add(count) + count;
                long long reportAt = nextReport.load();
                while (done >= reportAt) {
                    if (nextReport.compare_exchange_weak(reportAt, reportAt + 5000000)) {
                        const double elapsed = std::chrono::duration<double>(
                            std::chrono::steady_clock::now() - started).count();
                        std::lock_guard<std::mutex> lock(logMutex);
                        std::cerr << "进度: " << done << '/' << total
                                  << "，达标: " << hits.load()
                                  << "，速度: "
                                  << static_cast<long long>(done / elapsed)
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
    for (int i = 0; i < kThreadCount; ++i) {
        workers.emplace_back(scan);
    }
    for (auto& worker : workers) {
        worker.join();
    }
    if (workerError) {
        std::rethrow_exception(workerError);
    }

    output.close();
    const long long totalProcessed = processed.load();
    const long long totalHits = hits.load();
    if (totalProcessed != total) {
        throw std::runtime_error(
            "扫描号码数量不匹配: 预期 " + std::to_string(total) +
            ", 实际 " + std::to_string(totalProcessed));
    }
    std::cerr << "完成: 共检查 " << totalProcessed << " 个，达标 "
              << totalHits << " 个\n";
}

}  // namespace

int main(const int argc, char** argv) {
    try {
        run(parseArguments(argc, argv));
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "错误: " << error.what() << '\n';
        return 1;
    }
}
