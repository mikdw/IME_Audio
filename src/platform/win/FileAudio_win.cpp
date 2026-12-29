#include "services/FileAudioFactory.h"

#include "services/InProcessFileAudio.h"

FileAudio* createFileAudio(QObject* parent)
{
    return new InProcessFileAudio(parent);
}
