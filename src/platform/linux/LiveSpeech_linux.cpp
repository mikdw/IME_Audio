#include "services/LiveSpeechFactory.h"

#include "services/InProcessLiveSpeech.h"

LiveSpeech* createLiveSpeech(const AppConfig& config, QObject* parent)
{
    return new InProcessLiveSpeech(config, parent);
}
