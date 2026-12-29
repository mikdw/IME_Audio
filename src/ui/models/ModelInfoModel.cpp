#include "ModelInfoModel.h"
#include "sherpa/ModelBenchmarks.h"
#include "sherpa/SherpaConfig.h"
#include "sherpa/GpuVariant.h"
#include "sherpa/SherpaInstaller.h"
#include "ModelDownloadTracker.h"
#include <algorithm>

ModelInfoModel::ModelInfoModel(QObject* parent)
    : QAbstractListModel(parent)
{
}

int ModelInfoModel::rowCount(const QModelIndex& parent) const
{
    return parent.isValid() ? 0 : m_items.size();
}

QVariant ModelInfoModel::data(const QModelIndex& index, int role) const
{
    if (!index.isValid() || index.row() >= m_items.size()) return {};
    const ModelInfo& m = m_items.at(index.row());
    switch (role) {
    case Qt::DisplayRole:     return m.displayName;
    case RepoIdRole:          return m.repoId;
    case LanguagesRole:       return m.languages;
    case InstalledRole:       return m.installed;
    case BuiltinPunctRole:    return m.builtinPunct;
    case AutoLanguageRole:    return m.autoLanguage;
    case BenchmarkedRole:     return m.benchmarked;
    case ScoreRole:           return m.score;
    case RtfRole:             return m.rtf;
    case MetricRole:          return m.metric;
    case ScenarioScoresRole:
        if (m.longScore < 0 || m.shortScore < 0 || m.noisyScore < 0) return QVariantList{};
        return QVariantList{ m.longScore, m.shortScore, m.noisyScore };
    case BenchmarkFlagsRole:  return (m.unstable ? 1 : 0) | (m.weak ? 2 : 0);
    case AccuracyRatingRole:  return m.benchmarked ? ModelBenchmarks::accuracyRating(m.score) : 0.0;
    case SpeedRatingRole:     return m.benchmarked ? ModelBenchmarks::speedRating(m.rtf) : 0.0;
    case AccuracyLevelRole:   return m.benchmarked ? qRound(ModelBenchmarks::accuracyRating(m.score)) : 0;
    case SpeedLevelRole:      return m.benchmarked ? qRound(ModelBenchmarks::speedRating(m.rtf)) : 0;
    case DownloadStateRole:   return m_tracker ? static_cast<int>(m_tracker->info(downloadRepoOf(m)).state) : 0;
    case DownloadPercentRole: return m_tracker ? m_tracker->info(downloadRepoOf(m)).percent : 0;
    case DownloadTextRole:    return m_tracker ? m_tracker->info(downloadRepoOf(m)).text : QString();
    case DownloadRepoIdRole:  return downloadRepoOf(m);
    case GpuSizeMbRole:       return m.gpuSizeMb;
    case GpuStateRole:
        if (!m_gpuMode) return -1;
        if (m.gpuRepoId.isEmpty()) return static_cast<int>(GpuVariant::GpuState::Unsupported);
        return static_cast<int>(m.gpuInstalled ? GpuVariant::GpuState::Ready : GpuVariant::GpuState::NotInstalled);
    default:                  return {};
    }
}

QString ModelInfoModel::downloadRepoOf(const ModelInfo& m) const
{
    if (m_gpuMode && m_tracker && !m.gpuRepoId.isEmpty()
        && m_tracker->info(m.gpuRepoId).state != ModelDownloadTracker::State::None)
        return m.gpuRepoId;
    return m.repoId;
}

void ModelInfoModel::setTracker(ModelDownloadTracker* tracker)
{
    m_tracker = tracker;
    if (!tracker) return;
    connect(tracker, &ModelDownloadTracker::changed, this, [this](const QString& repoId) {
        for (int i = 0; i < m_items.size(); ++i) {
            if (m_items[i].repoId != repoId && m_items[i].gpuRepoId != repoId) continue;
            m_items[i].installed = SherpaInstaller::isInstalled(m_items[i].repoId);   // 下完的那一刻"已安装"也要跟着亮
            if (!m_items[i].gpuRepoId.isEmpty()) m_items[i].gpuInstalled = SherpaInstaller::isInstalled(m_items[i].gpuRepoId);
            const QModelIndex idx = index(i);
            emit dataChanged(idx, idx);
        }
    });
}

void ModelInfoModel::setGpuMode(bool gpuMode)
{
    if (m_gpuMode == gpuMode) return;
    m_gpuMode = gpuMode;
    if (m_items.isEmpty()) return;
    emit dataChanged(index(0), index(m_items.size() - 1));
}

void ModelInfoModel::setLanguage(const QString& language)
{
    beginResetModel();
    m_language = language;
    m_items.clear();
    // 注册表只返回实测可用的模型（见 ModelBenchmarks::isUsable），这里不再另行过滤
    for (const ModelEntry& e : ModelRegistry::GetModelEntriesByLanguage(language)) {
        if (e.repoPath.trimmed().isEmpty()) continue;
        ModelInfo m;
        m.displayName = e.displayName;
        m.repoId = e.repoPath;
        m.languages = ModelRegistry::GetLanguagesByRepo(e.repoPath);
        m.installed = SherpaInstaller::isInstalled(e.repoPath);
        if (const ModelDescriptor* d = ModelRegistry::Find(e.repoPath)) {
            m.builtinPunct = d->hasBuiltinPunctuation;
            m.autoLanguage = ModelRegistry::detectsLanguageAutomatically(*d, static_cast<int>(m.languages.size()));
            m.gpuRepoId = d->gpuRepoId;
            if (const ModelDescriptor* g = ModelRegistry::Find(d->gpuRepoId)) {
                m.gpuSizeMb = g->approxSizeMb;
                m.gpuInstalled = SherpaInstaller::isInstalled(d->gpuRepoId);
            }
        }
        if (const auto s = ModelBenchmarks::find(language, e.repoPath)) {
            m.benchmarked = true;
            m.score = s->score;
            m.rtf = s->rtf;
            m.metric = s->metric;
            m.longScore = s->longScore;
            m.shortScore = s->shortScore;
            m.noisyScore = s->noisyScore;
            m.unstable = s->unstable;
            m.weak = s->weak;
        }
        m.rank = m_items.size();
        m_items.push_back(m);
    }
    endResetModel();
}

void ModelInfoModel::setSort(SortKey key, Qt::SortOrder order)
{
    beginResetModel();
    std::sort(m_items.begin(), m_items.end(), [](const ModelInfo& a, const ModelInfo& b) { return a.rank < b.rank; });
    if (key != SortKey::Default) {
        const bool bestFirst = order == Qt::DescendingOrder;
        std::stable_sort(m_items.begin(), m_items.end(), [&](const ModelInfo& a, const ModelInfo& b) {
            if (a.benchmarked != b.benchmarked) return a.benchmarked;
            if (!a.benchmarked) return false;
            // 速度用 RTF 比较：越小越快，所以“最好在前”对应升序
            const double x = key == SortKey::Accuracy ? a.score : a.rtf;
            const double y = key == SortKey::Accuracy ? b.score : b.rtf;
            const bool higherIsBetter = key == SortKey::Accuracy;
            return (higherIsBetter == bestFirst) ? x > y : x < y;
        });
    }
    endResetModel();
}

void ModelInfoModel::refreshInstalled()
{
    for (int i = 0; i < m_items.size(); ++i) {
        if (!m_items[i].gpuRepoId.isEmpty()) m_items[i].gpuInstalled = SherpaInstaller::isInstalled(m_items[i].gpuRepoId);
        const bool installed = SherpaInstaller::isInstalled(m_items[i].repoId);
        if (installed == m_items[i].installed) continue;
        m_items[i].installed = installed;
        const QModelIndex idx = index(i);
        emit dataChanged(idx, idx, {InstalledRole});
    }
}

QString ModelInfoModel::preferredDisplayName() const
{
    if (m_items.isEmpty()) return {};
    const ModelInfo* best = nullptr;
    for (const ModelInfo& m : m_items) {
        if (!m.installed) continue;
        const double s = m.benchmarked ? m.score : -1.0;
        const double bestScore = best ? (best->benchmarked ? best->score : -1.0) : -2.0;
        if (s > bestScore) best = &m;
    }
    return (best ? *best : m_items.first()).displayName;
}

int ModelInfoModel::rowOfDisplayName(const QString& displayName) const
{
    for (int i = 0; i < m_items.size(); ++i) {
        if (m_items[i].displayName == displayName) return i;
    }
    return -1;
}

