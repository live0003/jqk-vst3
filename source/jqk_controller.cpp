// 剪气口 VST3 — Controller（实现）
#include "jqk_controller.h"
#include "plugids.h"
#include "jqk_params.h"

#include "public.sdk/source/vst/vstguieditor.h"

#include <cstdio>
#include <cstring>

using namespace Steinberg;
using namespace Steinberg::Vst;
using namespace VSTGUI;

namespace JQK {

static CFontRef MkFont(CCoord size)
{
    return CFontRef(new CFontDesc("Microsoft YaHei UI", size));
}

int g_guardMs = 20;
int g_startlateMs = 50;
int g_peakMode = 0;

//------------------------------------------------------------------------
Controller::Controller() {
}

tresult PLUGIN_API Controller::initialize(FUnknown* context) {
    tresult r = EditController::initialize(context);
    if (r != kResultOk) return r;

    parameters.addParameter(STR16("PeakMode"), nullptr, 3, 0.0, 0, kParamPeak);
    parameters.addParameter(STR16("Guard"), nullptr, 2, 0.0, 0, kParamGuard);
    parameters.addParameter(STR16("Tail"), nullptr, 6, 0.0, 0, kParamTail);
    parameters.addParameter(STR16("Segs"), nullptr, 1000, 0.0,
                            ParameterInfo::kIsReadOnly, kParamSegs);
    parameters.addParameter(STR16("Done"), nullptr, 1, 0.0,
                            ParameterInfo::kIsReadOnly, kParamDone);

    mDone = false;
    mSegs = 0;
    g_guardMs = 20;
    g_startlateMs = 0;
    g_peakMode = 0;

    // 关键：AU 每次应用效果都会新建实例并调 initialize，不能把用户选择清成默认。
    // 优先恢复上次落到文件的参数值（跨实例 / 跨进程都有效）。
    int fg = g_guardMs, fl = g_startlateMs, fp = g_peakMode;
    if (LoadParams(fg, fl, fp)) {
        int gi = 0, ti = 0, pi = 0;
        for (int i = 0; i < 3; ++i) if (kGuardValues[i] == fg) { gi = i; break; }
        for (int i = 0; i < 7; ++i) if (kTailValues[i] == fl) { ti = i; break; }
        for (int i = 1; i < 4; ++i) if (kPeakValues[i] == fp) { pi = i; break; }
        EditController::setParamNormalized(kParamGuard, gi / 2.0);
        EditController::setParamNormalized(kParamTail, ti / 6.0);
        EditController::setParamNormalized(kParamPeak, pi / 3.0);
        g_guardMs = fg;
        g_startlateMs = fl;
        g_peakMode = fp;
    }
    return kResultOk;
}

//------------------------------------------------------------------------
void Controller::syncFromParams() {
    const int pi = (int)(getParamNormalized(kParamPeak) * 3.0 + 0.5);
    const int gi = (int)(getParamNormalized(kParamGuard) * 2.0 + 0.5);
    const int ti = (int)(getParamNormalized(kParamTail) * 6.0 + 0.5);
    g_peakMode = (pi <= 0) ? 0 : kPeakValues[pi < 0 ? 0 : (pi > 3 ? 3 : pi)];
    g_guardMs = kGuardValues[gi < 0 ? 0 : (gi > 2 ? 2 : gi)];
    g_startlateMs = kTailValues[ti < 0 ? 0 : (ti > 6 ? 6 : ti)];
    // 不写文件：AU 会用自己缓存的旧值调这里，写了反而把面板的选择冲掉
}

void Controller::updateStatusText() {
    if (!mStatus) return;
    if (!mDone) {
        mStatus->setText("等待处理… 在 AU 里选中音频 → 效果 → 应用");
    } else if (mSegs > 0) {
        char buf[96];
        snprintf(buf, sizeof(buf), "完成：%d 处气口", mSegs);
        mStatus->setText(buf);
    } else {
        mStatus->setText("完成：未检出气口");
    }
    mStatus->invalid();
}

tresult PLUGIN_API Controller::setParamNormalized(ParamID tag, ParamValue value) {
    tresult r = EditController::setParamNormalized(tag, value);
    if (tag == kParamGuard || tag == kParamTail || tag == kParamPeak) {
        syncFromParams();
    } else if (tag == kParamSegs) {
        mSegs = (int)(value * 1000.0 + 0.5);
        updateStatusText();
    } else if (tag == kParamDone) {
        mDone = (value > 0.5);
        updateStatusText();
    }
    return r;
}

//------------------------------------------------------------------------
// 编辑视图
//------------------------------------------------------------------------
namespace {

class JQKEditor : public VSTGUIEditor, public IControlListener {
public:
    explicit JQKEditor(EditController* c) : VSTGUIEditor(c, nullptr) {}

    bool PLUGIN_API open(void* parent, const PlatformType& platformType) override;
    void PLUGIN_API close() override;

    void valueChanged(CControl* control) override;

private:
    Controller* ctrl() const { return (Controller*)getController(); }
    CTextLabel* mStatus = nullptr;
};

bool PLUGIN_API JQKEditor::open(void* parent, const PlatformType& platformType) {
    if (frame) return false;

    frame = new CFrame(CRect(0, 0, 660, 286), this);
    frame->setBackgroundColor(CColor(15, 18, 22, 255));

    CFrame* f = frame;

    // 标题
    auto* t1 = new CTextLabel(CRect(22, 14, 520, 42), "剪气口");
    t1->setFont(MkFont(18));
    t1->setFontColor(CColor(232, 238, 245, 255));
    t1->setHoriAlign(kLeftText);
    f->addView(t1);

    auto* t2 = new CTextLabel(CRect(22, 44, 640, 64),
                              "参数请在桌面「剪气口」面板里设置 · 此处只显示 · 结果写纯零 · 时长不变");
    t2->setFont(MkFont(11));
    t2->setFontColor(CColor(139, 154, 171, 255));
    t2->setHoriAlign(kLeftText);
    f->addView(t2);

    // 标签
    const char* names[3] = { "轻呼吸门槛", "字头保护", "字尾保留" };
    const CCoord xs[3] = { 22, 272, 462 };
    const CCoord ws[3] = { 236, 176, 176 };
    for (int i = 0; i < 3; ++i) {
        auto* l = new CTextLabel(CRect(xs[i], 84, xs[i] + ws[i], 104), names[i]);
        l->setFont(MkFont(11));
        l->setFontColor(CColor(139, 154, 171, 255));
        l->setHoriAlign(kLeftText);
        f->addView(l);
    }

    // 三个下拉：按落盘文件的真实值显示，避免被 AU 缓存的旧参数带偏。
    // 注意 COptionMenu 要按“索引”设，用 setValue(0..1) 只会停在第一项。
    int gi = 0, ti = 0, pi = 0;
    {
        int fg = 20, fl = 0, fp = 0;
        if (LoadParams(fg, fl, fp)) {
            for (int i = 0; i < 3; ++i) if (kGuardValues[i] == fg) { gi = i; break; }
            for (int i = 0; i < 7; ++i) if (kTailValues[i] == fl) { ti = i; break; }
            for (int i = 1; i < 4; ++i) if (kPeakValues[i] == fp) { pi = i; break; }
            ctrl()->setParamNormalized(kParamGuard, gi / 2.0);
            ctrl()->setParamNormalized(kParamTail, ti / 6.0);
            ctrl()->setParamNormalized(kParamPeak, pi / 3.0);
        } else {
            gi = (int)(ctrl()->getParamNormalized(kParamGuard) * 2.0 + 0.5);
            ti = (int)(ctrl()->getParamNormalized(kParamTail) * 6.0 + 0.5);
            pi = (int)(ctrl()->getParamNormalized(kParamPeak) * 3.0 + 0.5);
        }
        if (gi < 0) gi = 0; if (gi > 2) gi = 2;
        if (ti < 0) ti = 0; if (ti > 6) ti = 6;
        if (pi < 0) pi = 0; if (pi > 3) pi = 3;
    }

    // 三个下拉
    auto* mPeak = new COptionMenu(CRect(22, 106, 258, 134), this, kParamPeak);
    mPeak->addEntry("全部剪（默认）");
    mPeak->addEntry("只剪明显的 -25dB");
    mPeak->addEntry("中等 -30dB");
    mPeak->addEntry("较全 -35dB");
    mPeak->setCurrent(pi);
    mPeak->setMouseEnabled(false);
    f->addView(mPeak);

    auto* mGuard = new COptionMenu(CRect(272, 106, 448, 134), this, kParamGuard);
    mGuard->addEntry("20ms（默认）");
    mGuard->addEntry("40ms");
    mGuard->addEntry("60ms");
    mGuard->setCurrent(gi);
    mGuard->setMouseEnabled(false);
    f->addView(mGuard);

    auto* mTail = new COptionMenu(CRect(462, 106, 638, 134), this, kParamTail);
    mTail->addEntry("默认（50ms）");
    mTail->addEntry("不额外留（0ms）");
    mTail->addEntry("多留 40ms");
    mTail->addEntry("多留 80ms");
    mTail->addEntry("多留 120ms");
    mTail->addEntry("多留 160ms");
    mTail->addEntry("多留 200ms");
    mTail->setCurrent(ti);
    mTail->setMouseEnabled(false);
    f->addView(mTail);

    // 状态
    mStatus = new CTextLabel(CRect(22, 156, 640, 182),
                             "等待处理… 在 AU 里选中音频 → 效果 → 应用");
    mStatus->setFont(MkFont(12));
    mStatus->setFontColor(CColor(232, 238, 245, 255));
    mStatus->setHoriAlign(kLeftText);
    f->addView(mStatus);
    ctrl()->setStatusLabel(mStatus);

    // 说明
    auto* tip = new CTextLabel(
        CRect(22, 196, 640, 264),
        "处理在本地完成：引擎 = 剪气口工具目录下的 python + scripts/breath_cut.py\n"
        "找不到引擎时，设环境变量 JQK_TOOLROOT 指向工具目录（例如 D:\\剪气口工具_Windows_正式版_v1.9\\剪气口工具_Windows）");
    tip->setFont(MkFont(10));
    tip->setFontColor(CColor(110, 124, 140, 255));
    tip->setHoriAlign(kLeftText);
    f->addView(tip);

    f->setDirty(true);
    return f->open(parent, platformType);
}

void PLUGIN_API JQKEditor::close() {
    if (ctrl()) ctrl()->setStatusLabel(nullptr);
    mStatus = nullptr;
    if (frame) {
        frame->removeAll(true);
        frame->forget();
        frame = nullptr;
    }
}

void JQKEditor::valueChanged(CControl* control) {
    if (!control) return;
    const ParamID tag = (ParamID)control->getTag();
    const ParamValue v = (ParamValue)control->getValue();
    Controller* c = ctrl();
    if (!c) return;
    c->beginEdit(tag);
    c->setParamNormalized(tag, v);
    c->performEdit(tag, v);
    c->endEdit(tag);
    c->syncFromParams();
    // 只有用户在这个界面上真改了才落盘；宿主恢复参数走 setParamNormalized，不会到这里
    SaveParams(g_guardMs, g_startlateMs, g_peakMode);
}

} // namespace

IPlugView* PLUGIN_API Controller::createView(const char* name) {
    if (name && strcmp(name, ViewType::kEditor) != 0) return nullptr;
    return new JQKEditor(this);
}

} // namespace JQK
