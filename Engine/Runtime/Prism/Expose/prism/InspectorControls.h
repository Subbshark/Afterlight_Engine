// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once
#include "Controls.h"
#include "Containers.h"
#include "TextInput.h"
#include "Views.h"
#include <array>
#include <algorithm>

namespace prism {
// Paired with the Inspector's search field; the host supplies the section/category menu.
inline Ref<Button> makeInspectorSearchOptionsButton() {
    auto button=make<Button>("",Icon::Filter,ButtonStyle::Default);
    button->setAccessName("Browse Inspector sections");
    button->setTooltip("Browse Inspector sections and layout options");
    return button;
}
// Shared native inspector controls. The host owns all selection and transform transactions.
struct TransformRowControls {
    Ref<Vec3Field> field;
    Ref<ComboBox> mode;
    Ref<Button> reset, lock, key;
    Ref<Box> header;
};
inline TransformRowControls makeTransformRowControls(float step, bool rotation, bool scale, bool world, bool locked) {
    TransformRowControls row;
    row.field=make<Vec3Field>(step,2);
    row.field->setAxisLabelsVisible(false);
    if(rotation)row.field->setSuffix("\xC2\xB0");
    row.mode=make<ComboBox>(std::vector<std::string>{"Relative","World"},world?1:0);
    row.mode->setFixedWidth(88.f);
    row.reset=make<Button>("",Icon::Undo,ButtonStyle::Flat);
    row.key=make<Button>("",Icon::Key,ButtonStyle::Flat);
    row.key->setVisible(false);
    row.header=hbox(2.F);
    // Flexible combo absorbs narrow widths instead of forcing buttons outside the inspector.
    row.header->add(row.mode,Slot{1.F,{},HAlign::Fill,VAlign::Center});
    row.header->add(row.reset,Slot{0.F,{},HAlign::Left,VAlign::Center});
    if(scale) {
        row.lock=make<Button>("",locked?Icon::Lock:Icon::Unlock,ButtonStyle::Flat);
        row.lock->setCheckable(true);row.lock->setChecked(locked);
        row.header->add(row.lock,Slot{0.F,{},HAlign::Left,VAlign::Center});
    } else {
        // Reserve the scale-lock column so every mode and reset lines up vertically.
        // An inert button-shaped spacer follows the same density metrics as the real lock.
        auto spacer=make<Button>("",Icon::Unlock,ButtonStyle::Flat);
        class LockColumn final:public Widget {
        public: explicit LockColumn(Ref<Button> metric):m_metric(std::move(metric)){}
            Vec2 measure(Vec2 avail) override{return m_desired=constrain(m_metric->measure(avail));}
            bool hitSelf() const override{return false;}
        private:Ref<Button> m_metric;
        };
        row.header->add(make<LockColumn>(spacer),Slot{0.F,{},HAlign::Left,VAlign::Center});
    }
    row.header->add(row.key,Slot{0.F,{},HAlign::Left,VAlign::Center});
    return row;
}

// Preview + selector + one command row. In particular there is no separate type label, so an
// empty Material slot is compact and the same layout applies to Mesh, Texture and other previews.
class CompactAssetReference final : public Widget {
public:
    CompactAssetReference(Ref<Widget> preview,Ref<Widget> picker,std::array<Ref<Button>,3> actions)
      : m_preview(std::move(preview)),m_picker(std::move(picker)),m_actions(std::move(actions)) {
        addChild(m_preview);addChild(m_picker);for(auto& action:m_actions)addChild(action);
    }
    Vec2 measure(Vec2 avail) override {
        const float h=std::max(theme().controlH+2.f,theme().minTarget);
        m_preview->measure(avail);m_picker->measure(avail);
        for(auto& action:m_actions)action->measure({h,h});
        const float side=m_preview->desired().x;
        const float twoRows=std::max(m_preview->desired().y,m_picker->desired().y+1.f+h);
        // If very narrow, put the actions below both preview and picker, preserving touch targets.
        const bool narrow=avail.x < side+4.f+3.f*h;
        return m_desired=constrain({std::min(avail.x,side+4.f+std::max(3.f*h,m_picker->desired().x)),narrow?std::max(m_preview->desired().y,m_picker->desired().y)+1.f+h:twoRows});
    }
    void arrange(Rect r) override {
        m_rect=r;
        const float h=std::max(theme().controlH+2.f,theme().minTarget);
        const float side=std::min(m_preview->desired().x,std::max(0.f,r.w-38.f));
        const bool narrow=r.w < side+4.f+3.f*h;
        const float previewH=std::min(m_preview->desired().y,r.h);
        const float x=r.x+side+4.f;
        const float width=std::max(0.f,r.right()-x);
        const float pickerH=std::min(m_picker->desired().y,r.h);
        const float topH=narrow?std::max(previewH,pickerH):r.h;
        const float twoRows=pickerH+1.f+h;
        const float y=r.y+(narrow?0.f:std::max(0.f,(r.h-twoRows)*.5f));
        m_preview->arrange({r.x,r.y+std::max(0.f,(topH-previewH)*.5f),side,previewH});
        m_picker->arrange({x,y,width,pickerH});
        const float start=narrow?r.x:x, actionsY=narrow?r.y+topH+1.f:y+pickerH+1.f;
        const float actionW=std::min(h,std::max(0.f,(r.right()-start)/3.f));
        for(size_t i=0;i<m_actions.size();++i)
            m_actions[i]->arrange({start+float(i)*actionW,actionsY,actionW,std::min(h,std::max(0.f,r.bottom()-actionsY))});
    }
    bool hitSelf() const override {return false;}
private:
    Ref<Widget> m_preview,m_picker;
    std::array<Ref<Button>,3> m_actions;
};
struct AdvancedTransformControls {
    Ref<ComboBox> order, rotationMode;
    Ref<CheckBox> topLevel;
    std::array<Ref<CheckBox>,3> absolute;
    std::array<std::array<Ref<CheckBox>,3>,3> locks;
    Ref<Vec3Field> pivot;
    std::array<Ref<NumberField>,4> quaternion;
    Ref<Button> actions, resetPivot;
};
inline AdvancedTransformControls addAdvancedTransformControls(PropertyGrid& grid, int category) {
    AdvancedTransformControls c;
    c.actions=make<Button>("Copy / Paste / Reset",Icon::ChevronDown);c.actions->setAccessName("Transform actions");
    grid.addRow(category,"Actions",c.actions);
    c.topLevel=make<CheckBox>("",false);c.topLevel->setAccessName("Top Level");
    grid.addRow(category,"Top Level",c.topLevel,"Ignore every transform channel of the parent without leaving the hierarchy");
    static constexpr const char* absNames[]{"Absolute Location","Absolute Rotation","Absolute Scale"};
    for(std::size_t i=0;i<3;++i) {
        c.absolute[i]=make<CheckBox>("",false);c.absolute[i]->setAccessName(absNames[i]);
        grid.addRow(category,absNames[i],c.absolute[i],"This channel is authored in world space and no longer inherits the corresponding parent transform");
    }
    c.rotationMode=make<ComboBox>(std::vector<std::string>{"Euler","Quaternion"},0);
    c.order=make<ComboBox>(std::vector<std::string>{"XYZ","YXZ","ZYX","XZY","YZX","ZXY"},0);
    c.rotationMode->setAccessName("Rotation Mode");c.order->setAccessName("Rotation Order");
    grid.addRow(category,"Rotation Mode",c.rotationMode,"Choose the authoritative rotation representation");
    grid.addRow(category,"Rotation Order",c.order,"Change Euler order without changing the existing orientation");
    auto quat=hbox(3.f);
    static constexpr const char* axes[]{"X","Y","Z","W"};
    for(size_t i=0;i<4;++i) {
        c.quaternion[i]=make<NumberField>(i==3?1.f:0.f,.01f,3);
        c.quaternion[i]->setRange(-1.f,1.f);
        c.quaternion[i]->setAxisLabel(axes[i],i==0?theme().axisX:i==1?theme().axisY:i==2?theme().axisZ:theme().textDim);
        quat->add(c.quaternion[i],Slot{1.f,{}});
    }
    grid.addStackedRow(category,"Quaternion",quat,"Normalized quaternion; editable in Quaternion mode",{});
    c.pivot=make<Vec3Field>(.01f,2);c.pivot->setAxisLabelsVisible(false);
    c.resetPivot=make<Button>("",Icon::Undo,ButtonStyle::Flat);
    auto pivotTools=hbox(2.f);pivotTools->add(c.resetPivot);
    grid.addStackedRow(category,"Pivot Offset",c.pivot,"Editor gizmo center in local units",pivotTools);
    static constexpr const char* lockNames[]{"Location Lock","Rotation Lock","Scale Lock"};
    for(size_t group=0;group<3;++group) {
        auto row=hbox(6.f);
        for(size_t axis=0;axis<3;++axis) {
            c.locks[group][axis]=make<CheckBox>(axes[axis],false);c.locks[group][axis]->setAccessName(std::string(lockNames[group])+" "+axes[axis]);
            row->add(c.locks[group][axis],Slot{1.f,{}});
        }
        grid.addStackedRow(category,lockNames[group],row,"Lock local editor axes; runtime animation and physics remain unaffected",{});
    }
    return c;
}
} // namespace prism
