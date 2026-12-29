#include "sherpa/LocalRecognizerFactory.h"

#include <QCoreApplication>
#include <QDir>

#include "engine/EngineRecognizer.h"
#include "sherpa/ModelLoadNotice.h"
#include "sherpa/SherpaConfig.h"

// 第三方引擎出错时可能直接结束所在的进程，拦不住，所以放进单独的进程
LocalRecognizer* createLocalRecognizer(QObject* parent)
{
    using Punct = ModelRegistry::NeuralPunctModel;
    EngineRecognizer::Models models;
    models.exists = &ModelLoadNotice::modelExists;
    models.same = &ModelLoadNotice::sameModel;
    models.loadNotice = &ModelLoadNotice::forRecognizer;
    models.punctRepoId = Punct::repoId;
    models.punctLoadFinished = [](bool ok) { return Punct::state.loadFinished(ok); };
    models.punctBroken = [] { return Punct::state.isBroken(); };
    return new EngineRecognizer(QDir(QCoreApplication::applicationDirPath()).absoluteFilePath("ime_engine"),
                                std::move(models), parent);
}
