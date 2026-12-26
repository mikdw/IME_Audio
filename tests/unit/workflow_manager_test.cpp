#include <gtest/gtest.h>
#include <QObject>

#include "services/WorkflowManager.h"
#include "services/interfaces/workflow_interfaces.h"

class FakeRecorder : public IRecorder {
public:
    explicit FakeRecorder(QObject* parent = nullptr) : IRecorder(parent) {}

    bool startListening() override { ++startListeningCalls; return startReturns; }
    void stopListening() override { ++stopListeningCalls; if (emitUtteranceOnStop) emit utteranceReady(QByteArray("final"), 16000); }
    bool isListening() const override { return listening; }
    bool isPaused() const override { return paused; }
    void pause() override { paused = true; }
    void resume() override { paused = false; }
    void updateConfig() override { ++updateConfigCalls; }

    // 测试侧驱动上行信号
    void emitUtteranceReady(const QByteArray& pcm = QByteArray("x"), int sr = 16000) {
        emit utteranceReady(pcm, sr);
    }
    void emitVoiceStarted() { emit voiceStarted(); }
    void emitVoiceStopped() { emit voiceStopped(); }

    int startListeningCalls = 0;
    int stopListeningCalls = 0;
    int updateConfigCalls = 0;
    bool listening = false;
    bool paused = false;
    bool emitUtteranceOnStop = false;   // 模拟非连续模式 stopListening 产出最终 utterance
    bool startReturns = true;           // false=模拟开录失败（无权限/设备占用/VAD 未就绪）
};

class FakeTranscription : public ITranscription {
public:
    explicit FakeTranscription(QObject* parent = nullptr) : ITranscription(parent) {}
    void transcribe(const QByteArray&, int, int, int) override { ++transcribeCalls; }
    std::optional<quint64> nextSequence() const override { return sequence; }
    std::optional<quint64> sequence;
    void emitPending(quint64 seq) { emit transcriptionPending(seq, "source", language); }
    void emitTranslated(quint64 seq) { emit transcriptionTranslated(seq, "source", "done", language); }
    QString language;
    void emitFinished(bool ok, const QString& finalText = "txt") {
        emit transcriptionFinished(ok, ok ? "raw" : "err", finalText, ok ? "" : "boom");
    }
    int transcribeCalls = 0;
};

class FakeSherpaModel : public ISherpaModel {
public:
    explicit FakeSherpaModel(QObject* parent = nullptr) : ISherpaModel(parent) {}

    bool reloadModel(const AppConfig& cfg) override { ++reloadCalls; lastLoaded = cfg.sherpa.localModelRepoId; return reloadReturns; }
    void loadModelAsync(const AppConfig& cfg, bool) override { ++loadAsyncCalls; lastLoaded = cfg.sherpa.localModelRepoId; }
    bool isModelLoaded() const override { return loaded; }
    bool loadPending() const override { return pendingLoad; }
    void pauseIdleTimer() override { ++pauseIdleCalls; }
    void resumeIdleTimer() override { ++resumeIdleCalls; }


    void emitModelLoadFinished(bool ok) { loaded = ok; emit modelLoadFinished(ok); }
    void emitStaleLoadFinished(bool ok) { emit modelLoadFinished(ok); }

    bool reloadReturns = true;   // true=发起了异步加载（需等 modelLoadFinished）
    bool loaded = true;
    bool pendingLoad = false;
    int reloadCalls = 0;
    int loadAsyncCalls = 0;
    QString lastLoaded;
    int pauseIdleCalls = 0;
    int resumeIdleCalls = 0;
};

// ---- 测试夹具 ----

class WorkflowManagerTest : public ::testing::Test {
protected:
    void SetUp() override {
        config.continuousMode = false;   // 这组用例按“转完即结束”的单次模式写；默认值已改为打开
        rec = new FakeRecorder;
        trans = new FakeTranscription;
        sherpa = new FakeSherpaModel;
        wf = new WorkflowManager(config);   // 默认 backend=Sherpa
        wf->initialize(rec, trans, sherpa);
        // 父级联：删除 wf 时一并清理 fakes
        rec->setParent(wf);
        trans->setParent(wf);
        sherpa->setParent(wf);
    }
    void TearDown() override {
        delete wf;      // 子对象 rec/trans/sherpa 随 wf 的 parent 树销毁（见下）
    }

    AppConfig config;
    FakeRecorder* rec = nullptr;
    FakeTranscription* trans = nullptr;
    FakeSherpaModel* sherpa = nullptr;
    WorkflowManager* wf = nullptr;
};

// T2 smoke：构造 + start → 进入 Recording
TEST_F(WorkflowManagerTest, Smoke_StartEntersRecording) {
    wf->start();
    EXPECT_EQ(wf->state(), WorkflowState::Loading);     // 异步加载中
    EXPECT_EQ(sherpa->reloadCalls, 1);
    sherpa->emitModelLoadFinished(true);                // 模拟 worker 完成
    EXPECT_EQ(wf->state(), WorkflowState::Recording);
    EXPECT_EQ(rec->startListeningCalls, 1);
}

// T3 基础转移：utterance → transcribe → finished → Processing → (全完) → Recording
TEST_F(WorkflowManagerTest, Basic_RecordingToTranscribingToRecording) {
    wf->start();
    sherpa->emitModelLoadFinished(true);
    ASSERT_EQ(wf->state(), WorkflowState::Recording);

    rec->emitUtteranceReady();
    EXPECT_EQ(wf->state(), WorkflowState::Transcribing);
    EXPECT_EQ(trans->transcribeCalls, 1);

    trans->emitFinished(true);
    EXPECT_EQ(wf->state(), WorkflowState::Idle);   // 单句：转完回 Recording
}

// T3 门面透传
TEST_F(WorkflowManagerTest, Facade_CommandsForwardToCollaborators) {
    wf->applyRecorderConfig();
    EXPECT_EQ(rec->updateConfigCalls, 1);

    wf->togglePause();
    EXPECT_TRUE(rec->paused);
    wf->togglePause();
    EXPECT_FALSE(rec->paused);

    AppConfig cfg;
    wf->preloadModel(cfg);
    EXPECT_EQ(sherpa->loadAsyncCalls, 1);
}

// 文件转录期间换模型或刚好下载完：不能中途加载，结束后按最后的选择只加载一次
TEST_F(WorkflowManagerTest, PreloadWaitsUntilFileTranscriptionEnds) {
    wf->setPreloadHeld(true);
    config.sherpa.localModelRepoId = "first pick";
    wf->preloadModel(config);
    wf->preloadModel(config);
    config.sherpa.localModelRepoId = "last pick";   // 之后又改了设置：以结束那一刻的为准
    EXPECT_EQ(sherpa->loadAsyncCalls + sherpa->reloadCalls, 0);

    // 由 reloadModel 比较配置：同一个模型只换了语言也要重新加载，loadModelAsync(…, false) 会沿用旧的
    wf->setPreloadHeld(false);
    EXPECT_EQ(sherpa->loadAsyncCalls, 0);
    EXPECT_EQ(sherpa->reloadCalls, 1);
    EXPECT_EQ(sherpa->lastLoaded, "last pick");

    // 之后恢复正常，也不会把上一次的再加载一遍
    wf->setPreloadHeld(true);
    wf->setPreloadHeld(false);
    EXPECT_EQ(sherpa->reloadCalls, 1);
    wf->preloadModel(config);
    EXPECT_EQ(sherpa->loadAsyncCalls, 1);
}

// 转录期间没人要求换模型，结束时不该多加载一次
TEST_F(WorkflowManagerTest, FileTranscriptionAloneLoadsNothing) {
    wf->setPreloadHeld(true);
    wf->setPreloadHeld(false);
    EXPECT_EQ(sherpa->loadAsyncCalls + sherpa->reloadCalls, 0);
}

// 显卡版在转录期间装好：设置没变，reloadModel 认为不用动，还得走一遍普通预加载才会换上
TEST_F(WorkflowManagerTest, HeldPreloadStillPicksUpAGpuVariantInstalledMeanwhile) {
    sherpa->reloadReturns = false;
    wf->setPreloadHeld(true);
    wf->preloadModel(config);
    wf->setPreloadHeld(false);
    EXPECT_EQ(sherpa->reloadCalls, 1);
    EXPECT_EQ(sherpa->loadAsyncCalls, 1);
}

// 转录期间先选了本地模型、又改用云端识别：结束后不用再把本地模型装进内存
TEST_F(WorkflowManagerTest, HeldPreloadIsDroppedAfterSwitchingToCloud) {
    wf->setPreloadHeld(true);
    wf->preloadModel(config);
    config.backend = AsrBackendKind::Groq;
    wf->setPreloadHeld(false);
    EXPECT_EQ(sherpa->loadAsyncCalls + sherpa->reloadCalls, 0);
}

// T3 非法转移防御：Idle 直接收到 transcriptionFinished 被拒（状态不变且计数不被破坏）
TEST_F(WorkflowManagerTest, Illegal_IdleReceivesTranscriptionIgnored) {
    // 尚未 start，直接发 transcriptionFinished
    trans->emitFinished(true);
    EXPECT_EQ(wf->state(), WorkflowState::Idle);
    EXPECT_GE(wf->pendingCount(), 0);   // 计数不应被非法信号改负
}

// T4 R4 连说 3 句
TEST_F(WorkflowManagerTest, Burst_ThreeUtterancesInterleaved) {
    wf->start();
    sherpa->emitModelLoadFinished(true);
    ASSERT_EQ(wf->state(), WorkflowState::Recording);

    rec->emitUtteranceReady();        // 1
    rec->emitUtteranceReady();        // 2（处理中又说话）
    trans->emitFinished(true);        // 句1 完成
    rec->emitUtteranceReady();        // 3
    trans->emitFinished(true);        // 句2 完成
    trans->emitFinished(true);        // 句3 完成
    EXPECT_EQ(wf->state(), WorkflowState::Idle);
}

// T4 大量零间隔注入 10 句
TEST_F(WorkflowManagerTest, Burst_TenUtterancesNoGap) {
    wf->start();
    sherpa->emitModelLoadFinished(true);
    for (int i = 0; i < 10; ++i) rec->emitUtteranceReady();
    for (int i = 0; i < 10; ++i) trans->emitFinished(true);
    EXPECT_EQ(wf->state(), WorkflowState::Idle);
}

// T4 长时间 Recording 空闲后再次说话
TEST_F(WorkflowManagerTest, IdleLongRecordingThenSpeak) {
    wf->start();
    sherpa->emitModelLoadFinished(true);
    ASSERT_EQ(wf->state(), WorkflowState::Recording);
    // 不发任何信号（模拟长时间无声）
    rec->emitUtteranceReady();
    EXPECT_EQ(wf->state(), WorkflowState::Transcribing);
}

// T4 处理中又说话（Processing + UtteranceCaptured → Transcribing）
TEST_F(WorkflowManagerTest, ProcessingThenSpeakAgain) {
    wf->start();
    sherpa->emitModelLoadFinished(true);
    rec->emitUtteranceReady();          // → Transcribing
    trans->emitFinished(true);          // → Processing
    rec->emitUtteranceReady();          // 处理中又说话 → Transcribing
    EXPECT_EQ(wf->state(), WorkflowState::Idle);
    trans->emitFinished(true);
    EXPECT_EQ(wf->state(), WorkflowState::Idle);
}

// T5 停止冲刷（A 语义）：停止后仍有 2 句 → 全转完落 Idle
TEST_F(WorkflowManagerTest, Stop_FlushPendingToIdle) {
    wf->start();
    sherpa->emitModelLoadFinished(true);
    rec->emitUtteranceReady();          // pending 1
    rec->emitUtteranceReady();          // pending 2
    wf->stop();                         // → Stopping
    EXPECT_EQ(wf->state(), WorkflowState::Stopping);
    EXPECT_EQ(rec->stopListeningCalls, 1);
    trans->emitFinished(true);          // 句1
    EXPECT_EQ(wf->state(), WorkflowState::Stopping);
    trans->emitFinished(true);          // 句2 → 全完 → Idle
    EXPECT_EQ(wf->state(), WorkflowState::Idle);
}

// T5 从 Transcribing 停止
TEST_F(WorkflowManagerTest, Stop_FromTranscribingThenFlush) {
    wf->start();
    sherpa->emitModelLoadFinished(true);
    rec->emitUtteranceReady();          // → Transcribing, pending 1
    wf->stop();                         // → Stopping
    EXPECT_EQ(wf->state(), WorkflowState::Stopping);
    trans->emitFinished(true);
    EXPECT_EQ(wf->state(), WorkflowState::Idle);
}

// 预加载没完又换了模型就开始录音：先完成的是上一次的加载，不能当成这一次的失败而中止
TEST_F(WorkflowManagerTest, EarlierLoadFinishingDoesNotAbortTheRecording) {
    sherpa->loaded = false;
    sherpa->pendingLoad = true;
    wf->start();
    sherpa->emitModelLoadFinished(false);
    EXPECT_EQ(wf->state(), WorkflowState::Loading);
    sherpa->emitModelLoadFinished(true);
    EXPECT_EQ(wf->state(), WorkflowState::Loading);
    sherpa->pendingLoad = false;
    sherpa->emitModelLoadFinished(true);
    EXPECT_EQ(wf->state(), WorkflowState::Recording);
}

// 界面卡过一阵，两次加载都完成了才轮到处理第一条通知：以现在的模型为准
TEST_F(WorkflowManagerTest, StaleLoadResultDoesNotDecide) {
    sherpa->loaded = false;
    wf->start();
    sherpa->loaded = true;
    sherpa->emitStaleLoadFinished(false);
    EXPECT_EQ(wf->state(), WorkflowState::Recording);
}

// T5 Loading 中停止：modelLoadFinished 被忽略
TEST_F(WorkflowManagerTest, Stop_DuringLoadingIgnoresModelLoaded) {
    wf->start();                        // Loading
    wf->stop();                         // Stopping（pending==0 立即 Idle）
    EXPECT_EQ(wf->state(), WorkflowState::Idle);
    sherpa->emitModelLoadFinished(true); // 应被忽略
    EXPECT_EQ(wf->state(), WorkflowState::Idle);
}

// T5 冲刷期转录失败仍 drain 到 Idle（≥2 句，首句失败，验证后续仍继续 drain）
TEST_F(WorkflowManagerTest, Stop_FlushWithFailureStillIdle) {
    wf->start();
    sherpa->emitModelLoadFinished(true);
    rec->emitUtteranceReady();          // pending 1
    rec->emitUtteranceReady();          // pending 2
    wf->stop();                         // Stopping
    trans->emitFinished(false);         // 句1 失败，不应阻断冲刷
    EXPECT_EQ(wf->state(), WorkflowState::Stopping);
    trans->emitFinished(true);          // 句2 成功 → 全完 → Idle
    EXPECT_EQ(wf->state(), WorkflowState::Idle);
}

// T5 已加载快速路径：reloadModel 返 false → 直进 Recording
TEST_F(WorkflowManagerTest, Load_AlreadyLoadedFastPath) {
    sherpa->reloadReturns = false;
    wf->start();
    EXPECT_EQ(wf->state(), WorkflowState::Recording);  // 不经 Loading 等待
    EXPECT_EQ(rec->startListeningCalls, 1);
}

// T5 模型加载失败 → 经 Error 回到 Idle，并关掉已打开的麦克风
TEST_F(WorkflowManagerTest, Load_FailureClosesMicAndReturnsIdle) {
    QList<WorkflowState> states;
    QObject::connect(wf, &WorkflowManager::stateChanged, [&](WorkflowState s) { states << s; });

    wf->start();                        // Loading
    EXPECT_EQ(wf->state(), WorkflowState::Loading);
    sherpa->emitModelLoadFinished(false);
    EXPECT_TRUE(states.contains(WorkflowState::Error));   // 界面仍能收到出错通知
    EXPECT_EQ(wf->state(), WorkflowState::Idle);
    EXPECT_EQ(rec->stopListeningCalls, 1);
    EXPECT_EQ(sherpa->resumeIdleCalls, 1);
}

// 出错后热键必须仍可用：再次开始能正常进入录音
TEST_F(WorkflowManagerTest, Load_FailureThenRestartWorks) {
    wf->start();
    sherpa->emitModelLoadFinished(false);
    ASSERT_EQ(wf->state(), WorkflowState::Idle);

    wf->start();
    EXPECT_EQ(rec->startListeningCalls, 2);
    sherpa->emitModelLoadFinished(true);
    EXPECT_EQ(wf->state(), WorkflowState::Recording);
}

// 开录失败（权限/设备/VAD 未就绪）→ 回到 Idle，可再次开始
TEST_F(WorkflowManagerTest, StartListeningFailsReturnsIdle) {
    rec->startReturns = false;
    wf->start();
    EXPECT_EQ(wf->state(), WorkflowState::Idle);
    EXPECT_EQ(sherpa->reloadCalls, 0);  // 不应继续加载模型

    rec->startReturns = true;
    wf->start();
    EXPECT_EQ(rec->startListeningCalls, 2);
    EXPECT_NE(wf->state(), WorkflowState::Idle);
}

// 不在录音时到达的句子必须丢弃，否则文字会被打进前台窗口
TEST_F(WorkflowManagerTest, UtteranceInIdleDropped) {
    rec->emitUtteranceReady();
    EXPECT_EQ(trans->transcribeCalls, 0);
    EXPECT_EQ(wf->pendingCount(), 0);
    EXPECT_EQ(wf->state(), WorkflowState::Idle);
}

// T5 快速 start/stop 来回不卡死
TEST_F(WorkflowManagerTest, Rapid_StartStopConverges) {
    for (int i = 0; i < 5; ++i) {
        wf->start();
        sherpa->emitModelLoadFinished(true);
        wf->stop();
        trans->emitFinished(true);
    }
    EXPECT_TRUE(wf->state() == WorkflowState::Idle || wf->state() == WorkflowState::Recording);
}

// T6 continuousMode=false 停止后 utterance 才到达
// 真实情况：非连续模式下 stopListening() 经 finalizeSegmentIfNeeded 同步 emit utteranceReady，
// 即 utterance 在 stopRecording 进入 Stopping 之后、但 stop() 判定 m_pending 之前到达。
TEST_F(WorkflowManagerTest, ContinuousModeOff_StopThenUtteranceArrives) {
    rec->emitUtteranceOnStop = true;    // 模拟非连续模式 stopListening 产出最终句
    wf->start();
    sherpa->emitModelLoadFinished(true);
    ASSERT_EQ(wf->state(), WorkflowState::Recording);
    wf->stop();                         // → Stopping；stopListening 同步 emit utterance → m_pending=1 → 转 Transcribing
    EXPECT_EQ(wf->state(), WorkflowState::Transcribing);   // 已进入 Transcribing（非被拒，非卡在 Stopping）
    EXPECT_EQ(rec->stopListeningCalls, 1);
    // stopListening 已产出 utterance，正在转写；转完 → 全完 → Idle（m_stopping 持久意图生效）
    trans->emitFinished(true);
    EXPECT_EQ(wf->state(), WorkflowState::Idle);
}

// 按住说话按得太短：cancel 停止录音并丢掉最后一段，不送去识别，直接回到 Idle
TEST_F(WorkflowManagerTest, Cancel_DiscardsFinalUtteranceAndReturnsIdle) {
    rec->emitUtteranceOnStop = true;
    wf->start();
    sherpa->emitModelLoadFinished(true);
    ASSERT_EQ(wf->state(), WorkflowState::Recording);
    wf->cancel();
    EXPECT_EQ(rec->stopListeningCalls, 1);
    EXPECT_EQ(trans->transcribeCalls, 0);
    EXPECT_EQ(wf->state(), WorkflowState::Idle);

    // 之后正常的停止不受影响
    wf->start();
    sherpa->emitModelLoadFinished(true);
    wf->stop();
    EXPECT_EQ(trans->transcribeCalls, 1);
}

// T6 停止后多句连续到达（stopListening 出一句 + 仍可能再 buffer 一句）
TEST_F(WorkflowManagerTest, ContinuousModeOff_StopThenMultipleUtterances) {
    rec->emitUtteranceOnStop = true;
    wf->start();
    sherpa->emitModelLoadFinished(true);
    wf->stop();                         // Stopping；stopListening 出 1 句
    rec->emitUtteranceReady();          // pending +1（缓冲/后续句）
    trans->emitFinished(true);
    trans->emitFinished(true);
    EXPECT_EQ(wf->state(), WorkflowState::Idle);
}

// ---- 连续模式：m_stopping 不得触发关窗（回归 T6 续）----

class WorkflowManagerContinuousTest : public ::testing::Test {
protected:
    void SetUp() override {
        config.continuousMode.store(true);   // 关键：开启连续监听
        rec = new FakeRecorder;
        trans = new FakeTranscription;
        sherpa = new FakeSherpaModel;
        wf = new WorkflowManager(config);
        wf->initialize(rec, trans, sherpa);
        rec->setParent(wf); trans->setParent(wf); sherpa->setParent(wf);
    }
    void TearDown() override { delete wf; }

    AppConfig config;
    FakeRecorder* rec = nullptr;
    FakeTranscription* trans = nullptr;
    FakeSherpaModel* sherpa = nullptr;
    WorkflowManager* wf = nullptr;
};

// 连续模式：一句转录完成后应回到 Recording 常驻，绝不因冲刷关窗
TEST_F(WorkflowManagerContinuousTest, StaysRecordingAfterTranscription) {
    wf->start();
    sherpa->emitModelLoadFinished(true);
    rec->emitUtteranceReady();
    trans->emitFinished(true);
    EXPECT_EQ(wf->state(), WorkflowState::Recording);   // 非 Idle/关窗
}

// 连续模式：正常多句流转不关窗（模拟一会儿变 true 的历史残留场景）
TEST_F(WorkflowManagerContinuousTest, MultipleUtterancesStayRecording) {
    wf->start();
    sherpa->emitModelLoadFinished(true);
    for (int i = 0; i < 3; ++i) {
        rec->emitUtteranceReady();
        trans->emitFinished(true);
    }
    EXPECT_EQ(wf->state(), WorkflowState::Recording);
}

// 刚启动软件就录音：模型还在加载时说的第一句要收下并送去转录，加载完成后进入 Recording，
// 转完仍回 Recording 常驻，之后的句子照常处理（回归“第一句没识别后再说话没反应”）
TEST_F(WorkflowManagerContinuousTest, UtteranceDuringLoadingIsQueuedAndLaterOnesStillWork) {
    wf->start();
    ASSERT_EQ(wf->state(), WorkflowState::Loading);

    rec->emitUtteranceReady();                       // 加载中说的第一句
    EXPECT_EQ(trans->transcribeCalls, 1);
    EXPECT_EQ(wf->pendingCount(), 1);

    sherpa->emitModelLoadFinished(true);
    EXPECT_EQ(wf->state(), WorkflowState::Recording);
    trans->emitFinished(true);                        // 第一句结果回来
    EXPECT_EQ(wf->pendingCount(), 0);
    EXPECT_EQ(wf->state(), WorkflowState::Recording);

    rec->emitUtteranceReady();                        // 之后再说话仍然有反应
    EXPECT_EQ(trans->transcribeCalls, 2);
    EXPECT_EQ(wf->state(), WorkflowState::Transcribing);
    trans->emitFinished(true);
    EXPECT_EQ(wf->state(), WorkflowState::Recording);
}

// 第一句识别失败（或空文本）也不能让工作流卡住
TEST_F(WorkflowManagerContinuousTest, FirstUtteranceFailureDoesNotWedge) {
    wf->start();
    rec->emitUtteranceReady();
    sherpa->emitModelLoadFinished(true);
    trans->emitFinished(false);
    EXPECT_EQ(wf->pendingCount(), 0);
    EXPECT_EQ(wf->state(), WorkflowState::Recording);

    rec->emitUtteranceReady();
    trans->emitFinished(true, "");                    // 空文本
    EXPECT_EQ(wf->pendingCount(), 0);
    EXPECT_EQ(wf->state(), WorkflowState::Recording);
}

// 连续模式：用户显式 stop 仍应真正关窗（forceStop 路径）
TEST_F(WorkflowManagerContinuousTest, ExplicitStopClosesWindow) {
    wf->start();
    sherpa->emitModelLoadFinished(true);
    rec->emitUtteranceReady();
    trans->emitFinished(true);
    EXPECT_EQ(wf->state(), WorkflowState::Recording);

    wf->stop();                       // 连续模式下显式停止
    EXPECT_EQ(wf->state(), WorkflowState::Idle);
}

// 连续模式：stopListening 冲刷出 VAD 里未结束的最后一句，转完必须落 Idle，
// 而不是因连续模式规则回到 Recording（录音已停，卡在 Recording 等于状态错乱）
TEST_F(WorkflowManagerContinuousTest, StopFlushesTailThenIdle) {
    rec->emitUtteranceOnStop = true;
    wf->start();
    sherpa->emitModelLoadFinished(true);
    wf->stop();
    EXPECT_EQ(trans->transcribeCalls, 1);   // 尾句已送转录，没有丢
    trans->emitFinished(true);
    EXPECT_EQ(wf->state(), WorkflowState::Idle);
}

// 连续模式：停止时队列里还有句子 + 冲刷出尾句，全部转完才落 Idle
TEST_F(WorkflowManagerContinuousTest, StopWithPendingAndTailThenIdle) {
    rec->emitUtteranceOnStop = true;
    wf->start();
    sherpa->emitModelLoadFinished(true);
    rec->emitUtteranceReady();
    wf->stop();
    EXPECT_EQ(trans->transcribeCalls, 2);
    trans->emitFinished(true);
    EXPECT_NE(wf->state(), WorkflowState::Recording);
    trans->emitFinished(true);
    EXPECT_EQ(wf->state(), WorkflowState::Idle);
}

// 连续模式：模型加载失败时关麦克风冲刷出的尾句不能送去转录
TEST_F(WorkflowManagerContinuousTest, LoadFailureDropsFlushedTail) {
    rec->emitUtteranceOnStop = true;
    wf->start();
    sherpa->emitModelLoadFinished(false);
    EXPECT_EQ(rec->stopListeningCalls, 1);
    EXPECT_EQ(trans->transcribeCalls, 0);
    EXPECT_EQ(wf->state(), WorkflowState::Idle);
}

// 连续模式：停止后再次开始，仍能正常常驻 Recording（停止标记不能残留）
TEST_F(WorkflowManagerContinuousTest, RestartAfterStopStaysRecording) {
    rec->emitUtteranceOnStop = true;
    wf->start();
    sherpa->emitModelLoadFinished(true);
    wf->stop();
    trans->emitFinished(true);
    ASSERT_EQ(wf->state(), WorkflowState::Idle);

    rec->emitUtteranceOnStop = false;
    wf->start();
    sherpa->emitModelLoadFinished(true);
    rec->emitUtteranceReady();
    trans->emitFinished(true);
    EXPECT_EQ(wf->state(), WorkflowState::Recording);
}

// 模型加载期间(Loading 态)用户说话：utterance 应进入转录队列，不丢弃/不缓冲
TEST_F(WorkflowManagerTest, LoadingState_UtteranceStillTranscribed) {
    sherpa->reloadReturns = true;   // 触发异步加载 → 进入 Loading 态
    wf->start();
    EXPECT_EQ(wf->state(), WorkflowState::Loading);

    // 加载尚未完成时就说话
    rec->emitUtteranceReady(QByteArray("hello"), 16000);

    // 关键契约：Loading 态的 utterance 仍走转录（不进私有缓冲、不丢）
    EXPECT_EQ(trans->transcribeCalls, 1);
    EXPECT_EQ(wf->pendingCount(), 1);
    // 状态机不允许 Loading 直接转 Transcribing，utterance 已入队、state 保持 Loading 等待模型加载
    EXPECT_EQ(wf->state(), WorkflowState::Loading);

    // 加载完成后，排队的转录随后被处理（这里 Fake 直接完成）
    sherpa->emitModelLoadFinished(true);
    EXPECT_EQ(wf->state(), WorkflowState::Recording);
    trans->emitFinished(true);
    // 非连续模式下单句转录完成 → 回到 Idle（Loading 期间说的那句已被正常转录，未丢失）
    EXPECT_EQ(wf->state(), WorkflowState::Idle);
}

// 回归：模型已加载(sameConfig 快速路径)时，startRecording 直接进 Recording，utterance 正常转录
TEST_F(WorkflowManagerTest, AlreadyLoaded_StartGoesStraightToRecording) {
    sherpa->reloadReturns = false;  // 已加载 → 不走异步加载
    wf->start();
    EXPECT_EQ(wf->state(), WorkflowState::Recording);
    EXPECT_EQ(sherpa->loadAsyncCalls, 0);  // 不应再次入队 Load

    rec->emitUtteranceReady(QByteArray("hi"), 16000);
    EXPECT_EQ(trans->transcribeCalls, 1);
}


// 扣下的上一段拼上本段重识别时要标出来：那一句的流式文字只有后半段，不能顶替识别结果
TEST_F(WorkflowManagerTest, CaptionSignals_MergedUtteranceIsMarked) {
    config.continuousMode = true;
    config.polish.translateEnabled = false;
    wf->setCompletionScorer([](const QString&) { return 0.1f; });
    QList<bool> merged;
    QObject::connect(wf, &WorkflowManager::utteranceAccepted, wf, [&](quint64, bool m) { merged << m; });

    sherpa->reloadReturns = false;
    wf->start();
    rec->emitUtteranceReady();
    trans->emitFinished(true, "and then");   // 没说完：扣下
    rec->emitUtteranceReady();
    EXPECT_EQ(merged, (QList<bool>{false, true}));
}

// 实时字幕依赖：每接收一句发一次 accepted，每句结束发一次 finished，两者成对

TEST_F(WorkflowManagerTest, CaptionSignals_AcceptedAndFinishedStayPaired) {
    int accepted = 0;
    QStringList finished;
    QObject::connect(wf, &WorkflowManager::utteranceAccepted, wf, [&]() { ++accepted; });
    QObject::connect(wf, &WorkflowManager::utteranceFinished, wf, [&](const QString& t) { finished << t; });

    sherpa->reloadReturns = false;
    wf->start();
    ASSERT_EQ(wf->state(), WorkflowState::Recording);

    rec->emitUtteranceReady();
    rec->emitUtteranceReady();
    EXPECT_EQ(accepted, 2);
    EXPECT_TRUE(finished.isEmpty());

    trans->emitFinished(true, "first");
    trans->emitFinished(true, "second");
    EXPECT_EQ(finished, (QStringList{"first", "second"}));
}

TEST_F(WorkflowManagerTest, CaptionSignals_FinishedCarriesAcceptedId) {
    QList<quint64> acceptedIds, finishedIds;
    QObject::connect(wf, &WorkflowManager::utteranceAccepted, wf, [&](quint64 id) { acceptedIds << id; });
    QObject::connect(wf, &WorkflowManager::utteranceFinished, wf,
                     [&](const QString&, quint64 id) { finishedIds << id; });

    sherpa->reloadReturns = false;
    wf->start();
    rec->emitUtteranceReady();
    rec->emitUtteranceReady();
    trans->emitFinished(true, "first");
    trans->emitFinished(true, "second");
    ASSERT_EQ(acceptedIds.size(), 2);
    EXPECT_NE(acceptedIds[0], 0u);
    EXPECT_NE(acceptedIds[0], acceptedIds[1]);
    EXPECT_EQ(finishedIds, acceptedIds);
}

TEST_F(WorkflowManagerTest, CaptionSignals_FailureAndEmptyTextFinishWithEmptyString) {
    QStringList finished;
    QObject::connect(wf, &WorkflowManager::utteranceFinished, wf, [&](const QString& t) { finished << t; });

    sherpa->reloadReturns = false;
    wf->start();
    rec->emitUtteranceReady();
    rec->emitUtteranceReady();
    trans->emitFinished(false);        // 识别失败：字幕里的浅色文字必须能被清掉
    trans->emitFinished(true, "");     // 空文本
    ASSERT_EQ(finished.size(), 2);
    EXPECT_TRUE(finished[0].isEmpty());
    EXPECT_TRUE(finished[1].isEmpty());
}

TEST_F(WorkflowManagerTest, CaptionSignals_DroppedUtteranceIsNotAccepted) {
    int accepted = 0;
    QObject::connect(wf, &WorkflowManager::utteranceAccepted, wf, [&]() { ++accepted; });
    rec->emitUtteranceReady();         // Idle 态：被丢弃，不能让字幕多出一个永远等不到结果的位置
    EXPECT_EQ(accepted, 0);
}

// ---- 每一句只结算一次 ----

class WorkflowSettleTest : public WorkflowManagerTest {
protected:
    void SetUp() override {
        WorkflowManagerTest::SetUp();
        config.continuousMode = true;
        config.polish.translateEnabled = false;
        sherpa->reloadReturns = false;
        QObject::connect(wf, &WorkflowManager::utteranceAccepted, wf, [this](quint64 id) { accepted << id; });
        QObject::connect(wf, &WorkflowManager::utteranceSettled, wf, [this](quint64 id) {
            settled << id;
            events << QString("settled %1").arg(id);
        });
        QObject::connect(wf, &WorkflowManager::transcriptionResultReady, wf,
                         [this](const QString& text) { events << "row " + text; });
    }
    QList<quint64> accepted, settled;
    QStringList events;
};

TEST_F(WorkflowSettleTest, TranslatedSentenceIsSettledOnce) {
    config.polish.translateEnabled = true;
    wf->start();
    trans->sequence = 5;
    rec->emitUtteranceReady();
    trans->sequence = 6;
    rec->emitUtteranceReady();
    trans->emitPending(5);
    EXPECT_EQ(settled, (QList<quint64>{ accepted[0] }));
    trans->emitTranslated(5);
    trans->emitFinished(true);
    trans->emitTranslated(6);
    trans->emitFinished(false);
    EXPECT_EQ(settled, accepted);
}

TEST_F(WorkflowSettleTest, RowIsDeliveredBeforeTheSentenceIsSettled) {
    wf->start();
    rec->emitUtteranceReady();
    trans->emitFinished(true, "hello");
    EXPECT_EQ(events, (QStringList{ "row hello", QString("settled %1").arg(accepted[0]) }));
}

TEST_F(WorkflowSettleTest, FailedAndEmptySentencesAreSettled) {
    wf->start();
    rec->emitUtteranceReady();
    rec->emitUtteranceReady();
    trans->emitFinished(false);
    trans->emitFinished(true, "");
    EXPECT_EQ(settled, accepted);
}

TEST_F(WorkflowSettleTest, HeldSentenceIsSettledAfterTheMerge) {
    wf->setCompletionScorer([](const QString&) { return 0.1f; });
    wf->start();
    rec->emitUtteranceReady();
    trans->emitFinished(true, "and then");
    EXPECT_TRUE(settled.isEmpty());
    rec->emitUtteranceReady();
    trans->emitFinished(true, "and then we left.");
    EXPECT_EQ(settled, accepted);
}

TEST_F(WorkflowSettleTest, SequenceNumbersFromTheEarlierSessionAreForgotten) {
    wf->start();
    trans->sequence = 5;
    rec->emitUtteranceReady();
    trans->emitFinished(true);
    wf->stop();
    settled.clear();
    wf->start();
    trans->emitPending(5);
    EXPECT_TRUE(settled.isEmpty());
}

TEST_F(WorkflowSettleTest, RecognizedTextCarriesTheSentenceId) {
    QList<std::pair<quint64, QString>> recognized;
    QObject::connect(wf, &WorkflowManager::utteranceRecognized, wf,
                     [&](quint64 id, const QString& text) { recognized.append({ id, text }); });
    wf->start();
    trans->sequence = 5;
    rec->emitUtteranceReady();
    trans->emitPending(5);   // 要翻译的句子：原文先到
    trans->emitFinished(true);
    EXPECT_EQ(recognized, (QList<std::pair<quint64, QString>>{ { accepted[0], "source" }, { accepted[0], "raw" } }));
}

TEST_F(WorkflowManagerTest, AutoLanguageNeverInjectsNorOffersToFilter) {
    config.sherpa.autoLanguage = "tl";
    QStringList injected, offered, results;
    wf->setInjector([&](const QString& t) { injected << t; return true; });
    wf->setInjectFilter([&](const QString& t) { offered << t; return false; });
    QObject::connect(wf, &WorkflowManager::transcriptionResultReady, [&](const QString& t) { results << t; });
    wf->start();
    sherpa->emitModelLoadFinished(true);
    rec->emitUtteranceReady();
    trans->emitFinished(true, "hello");
    wf->stop();
    EXPECT_TRUE(injected.isEmpty());
    EXPECT_TRUE(offered.isEmpty());
    EXPECT_EQ(results, QStringList{ "hello" });   // 历史记录照旧
}

TEST_F(WorkflowManagerTest, AutoLanguageDoesNotHoldIncompleteSentences) {
    config.sherpa.autoLanguage = "en";
    QStringList results;
    wf->setCompletionScorer([](const QString&) { return 0.0f; });
    QObject::connect(wf, &WorkflowManager::transcriptionResultReady, [&](const QString& t) { results << t; });
    wf->start();
    sherpa->emitModelLoadFinished(true);
    rec->emitUtteranceReady();
    trans->emitFinished(true, "and");
    EXPECT_EQ(results, QStringList{ "and" });
}

// 自动模式按连续监听断句：单次模式的设置下转完一句也继续听
TEST_F(WorkflowManagerTest, AutoLanguageKeepsListeningAfterAnUtterance) {
    config.sherpa.autoLanguage = "en";
    wf->start();
    sherpa->emitModelLoadFinished(true);
    rec->emitUtteranceReady();
    trans->emitFinished(true);
    EXPECT_EQ(wf->state(), WorkflowState::Recording);
}

TEST_F(WorkflowManagerTest, SentenceLanguageIsForwarded) {
    QStringList seen;
    QObject::connect(wf, &WorkflowManager::utterancePending,
                     [&](quint64, const QString&, const QString& language) { seen << "pending " + language; });
    QObject::connect(wf, &WorkflowManager::utteranceTranslated,
                     [&](quint64, const QString&, const QString&, const QString& language) { seen << "translated " + language; });
    trans->language = "tl";
    trans->emitPending(1);
    trans->emitTranslated(1);
    EXPECT_EQ(seen, (QStringList{ "pending tl", "translated tl" }));
}
