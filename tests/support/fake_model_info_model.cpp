// ModelInfoModel 的测试替身：真实现要读 sherpa 的模型目录（连着 sherpa-onnx），测试里链接不进来。
// 这里只给固定的三行，让 ModelListWidget 的版面（行高、表头、列表总高）能用真代码测。
#include "ui/models/ModelInfoModel.h"

ModelInfoModel::ModelInfoModel(QObject* parent) : QAbstractListModel(parent) {}

int ModelInfoModel::rowCount(const QModelIndex& parent) const
{
    return parent.isValid() ? 0 : int(m_items.size());
}

QVariant ModelInfoModel::data(const QModelIndex& index, int role) const
{
    if (!index.isValid() || index.row() >= m_items.size()) return {};
    if (role == Qt::DisplayRole) return m_items[index.row()].displayName;
    return {};
}

void ModelInfoModel::setLanguage(const QString& language)
{
    beginResetModel();
    m_language = language;
    m_items.clear();
    for (const char* name : { "Model A", "Model B", "Model C" }) {
        ModelInfo info;
        info.displayName = QLatin1String(name);
        m_items.append(info);
    }
    endResetModel();
}

void ModelInfoModel::setTracker(ModelDownloadTracker* tracker) { m_tracker = tracker; }
void ModelInfoModel::setGpuMode(bool gpuMode) { m_gpuMode = gpuMode; }
void ModelInfoModel::refreshInstalled() {}
void ModelInfoModel::setSort(SortKey, Qt::SortOrder) {}
QString ModelInfoModel::downloadRepoOf(const ModelInfo& m) const { return m.repoId; }
QString ModelInfoModel::preferredDisplayName() const { return {}; }

int ModelInfoModel::rowOfDisplayName(const QString& displayName) const
{
    for (int i = 0; i < m_items.size(); ++i) {
        if (m_items[i].displayName == displayName) return i;
    }
    return -1;
}
