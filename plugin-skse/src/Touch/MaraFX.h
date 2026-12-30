#pragma once

// The visual and sound effects of Mara's Touch: 135 baked meshes (hand lights,
// trails, the flower on the ground, dust, the impact) and three sound mixes.
#include "Core/GameFile.h"
#include <RE/B/BSModelDB.h>
#include <RE/B/BSTimer.h>
#include <RE/I/ID.h>

namespace LFW::Touch
{
class MaraFX {
    using Point=RE::NiPoint3;
    using Node=RE::NiPointer<RE::NiAVObject>;
    struct Sprite { Node node; unsigned id{999}; };
    std::array<RE::NiPointer<RE::NiNode>,135> library{};
    RE::NiPointer<RE::NiNode> parent;
    std::array<RE::BSResource::ID,3> cues{};
    std::array<Sprite,2> hands;
    std::array<std::array<Sprite,4>,2> trails;
    std::array<std::array<Point,4>,2> last{};
    float sampledAt{-1.f};
    Sprite flower,dust,threads,burst,core;
    RE::BSSoundHandle wind;
    static void Drop(Sprite& s) {
        if(s.node && s.node->parent)s.node->parent->DetachChild(s.node.get());
        s.node.reset();s.id=999;
    }
    bool Place(Sprite& s,unsigned id,Point at,float size,const RE::NiMatrix3& axes) {
        if(!parent || id>=library.size() || !library[id])return false;
        if(s.id!=id || !s.node || s.node->parent!=parent.get()){
            Drop(s);
            auto* source=library[id].get();
            s.node.reset(static_cast<RE::NiAVObject*>(source->Clone()));
            if(!s.node || s.node.get()==source){s.node.reset();return false;}
            parent->AttachChild(s.node.get());
            if(s.node->parent!=parent.get()){s.node.reset();return false;}
            s.id=id;
        }
        RE::NiTransform t;
        t.translate=at;t.rotate=axes;t.scale=size;
        s.node->local=parent->world.Invert()*t;
        RE::NiUpdateData data{};
        data.time=static_cast<float>(RE::BSTimer::GetSingleton()->smoothedRunTimeMS)*.001f;
        s.node->Update(data);
        return true;
    }
    static bool Play(RE::BSResource::ID& cue,Point p,RE::BSSoundHandle& sound){
        auto* mgr=RE::BSAudioManager::GetSingleton();
        if(!mgr)return false;
        mgr->GetSoundHandleByFile(sound,cue,0x1A,64);
        if(!sound.IsValid())return false;
        sound.SetPosition(p);return sound.Play();
    }
public:
    bool Load(){
        for(unsigned i=0;i<library.size();++i){
            const auto path=fmt::format(R"(Lifewarden\Mara01\Mara{:03}.nif)",i);
            RE::BSModelDB::Demand(path.c_str(),library[i],RE::BSModelDB::DBTraits::ArgsType{});
            if(!library[i]){SKSE::log::error("Missing FX {}",path);return false;}
        }

        for(unsigned i=0;i<cues.size();++i){
            auto file=fmt::format(R"(Sound\FX\Lifewarden\Mara01\Cue{}.wav)",i);
            if(!LFW::Core::GameHasFile(file))return false;
            cues[i].GenerateFromPath(file.c_str());
        }
        return true;
    }
    void Sound(unsigned i,Point p){

        if(!Play(cues[i],p,wind))SKSE::log::warn("Could not play cue {}",i);
    }
    bool Begin(RE::PlayerCharacter* p){
        auto* root=p->Get3D(false);
        if(!root || !root->parent)return false;
        parent.reset(root->parent);
        return true;
    }

static float Ramp(float v){v=std::clamp(v,0.f,1.f);return v*v*(3-2*v);}
    void Charge(float t,float clock,float power,Point feet,float scale,Point l,Point r,bool body){
        if(power<.025f){
            for(auto& s:hands)Drop(s);
            for(auto& a:trails)for(auto& s:a)Drop(s);
            Drop(flower);Drop(dust);Drop(threads);sampledAt=-1;return;
        }
        const float level=std::min(1.f,power/1.29f);
        const float theta=.28f*t;
        const RE::NiMatrix3 m({cosf(theta),sinf(theta),0},{-sinf(theta),cosf(theta),0},{0,0,1});
        Place(flower,16+unsigned(15*level+.5f),feet,scale*(.84f+.16f*Ramp((clock-.5f)/1.8f)),m);
        Place(dust,32+unsigned(t*16.8f)%30,feet,scale*std::min(1.f,2.5f*power),m);
        if(!body){
            // First person or a released pose: the ground and the target keep their effects, the hands do not.
            for(auto& s:hands)Drop(s);
            for(auto& a:trails)for(auto& s:a)Drop(s);
            Drop(threads);sampledAt=-1;return;
        }
        for(unsigned i=0;i<2;++i){
            auto p=i?r:l;
            Place(hands[i],(unsigned(t*16.f)+7*i)%16,p,scale*sqrtf(power),m);
            auto& hist=last[i];
            if(sampledAt<0)hist.fill(p);
            else if(t-sampledAt>=.039f){
                for(int k=3;k>0;--k)hist[k]=hist[k-1];
                hist[0]=p;
            }
            auto at=p;
            for(unsigned k=0;k<4;++k){
                auto dir=hist[k]-at;
                float len=dir.Unitize();
                auto& s=trails[i][k];
                if(len<.8f||len>36.f)Drop(s);
                else {
                    auto y=dir.Cross(Point{0,0,1});if(y.Unitize()<.01f){y=dir.Cross(Point{1,0,0});y.Unitize();}
                    Place(s,127+2*k+i,(at+hist[k])*.5f,len,RE::NiMatrix3(y.Cross(dir),y,dir).Transpose());
                }
                at=hist[k];
            }
        }
        if(t-sampledAt>=.039f)sampledAt=t;
        float b=power*Ramp((clock-1.67f)/.45f)*(1-Ramp((clock-2.47f)/.32f));
        Point dir=r-l;float len=dir.Unitize();
        if(b>.04f&&len>1.f&&len<135.f){
            auto y=dir.Cross(Point{0,0,1});if(y.Unitize()<.01f){y=dir.Cross(Point{1,0,0});y.Unitize();}
            Place(threads,119+std::min(7u,unsigned(7*b)),(l+r)*.5f,len,RE::NiMatrix3(y.Cross(dir),y,dir).Transpose());
        }else Drop(threads);
    }
    void Impact(Point feet,Point chest,float age,float scale){
        if(age>=1.36f){Drop(burst);Drop(core);return;}
        Place(burst,62+std::min(40u,unsigned(age*30)),feet,scale,RE::NiMatrix3{});
        float strength=Ramp((age+.018f)/.086f)*expf(-std::max(0.f,age-.14f)*2.84f)*(1-Ramp((age-.94f)/.36f));
        if(strength<.025f)Drop(core);
        else {
            auto eye=RE::PlayerCamera::GetActiveCameraPosition()-chest;eye.Unitize();
            Place(core,103+unsigned(15*strength+.5f),chest+(eye*13.f+Point{0,0,5})*scale,scale,RE::NiMatrix3{});
        }
    }
    // The art of a cast that a new one cut: it keeps where it was and shrinks (a_k is the ratio to the last frame).
    static void Shrink(Sprite& s,float a_k){if(s.node)s.node->local.scale*=a_k;}
    using Leftovers=std::vector<RE::NiPointer<RE::NiAVObject>>;
    static void Take(Sprite& s,Leftovers& o){if(s.node)o.push_back(std::move(s.node));s.node.reset();s.id=999;}
    // The nodes of the cast that a new one cut go to a_out, still attached; the sound fades and the object is empty again.
    void Surrender(Leftovers& o,bool){
        for(auto& s:hands)Take(s,o);
        for(auto& a:trails)for(auto& s:a)Take(s,o);
        Take(flower,o);Take(dust,o);Take(threads,o);Take(burst,o);Take(core,o);
        Reset();
    }
    void FadeHands(float a_k){
        for(auto& s:hands)Shrink(s,a_k);
        for(auto& a:trails)for(auto& s:a)Shrink(s,a_k);
        Shrink(flower,a_k);Shrink(dust,a_k);Shrink(threads,a_k);Shrink(burst,a_k);Shrink(core,a_k);
    }
    void Reset(){
        sampledAt=-1;
        for(auto& s:hands)Drop(s);
        for(auto& a:trails)for(auto& s:a)Drop(s);
        Drop(flower);Drop(dust);Drop(threads);Drop(burst);Drop(core);

        if(wind.IsValid()&&wind.IsPlaying())wind.FadeOutAndRelease(70);
        wind=RE::BSSoundHandle{};
        parent.reset();
    }
};
}
