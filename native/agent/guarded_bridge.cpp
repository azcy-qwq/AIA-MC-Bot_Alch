#include "engine.hpp"

namespace mc {
J Engine::guardedBridge(P goal,const J& live,const std::string& material){
  P feet=point(live.at("pos"));
  if(feet[1]!=goal[1])throw Failure("bad_args","水平搭路的终点须与 Alch 脚部同高",{{"feet",jp(feet)},{"target",jp(goal)}});
  int placed=0;
  if(feet==goal)return {{"reached",true},{"pos",jp(feet)},{"placed",placed}};
  const auto startDimension=dimension;
  auto checkPosition=[&](const J& s){
    if(dimension!=startDimension||point(s.at("pos"))!=feet||!s.value("on_ground",false)||s.value("in_water",false)||s.value("in_lava",false))
      throw Failure("unsafe_navigation","搭路中当前位置已改变或未站稳",{{"expected",jp(feet)},{"actual",s.at("pos")}});
  };
  checkPosition(live);
  safeStand(feet);
  const bool shield=count(inventory(),"shield")>0||(live.contains("offhand")&&live["offhand"].is_object()&&name(live["offhand"])=="shield");
  const J types={"arrow","spectral_arrow","trident","small_fireball","fireball","shulker_bullet","wither_skull","wind_charge","breeze_wind_charge","snowball","egg","llama_spit"};
  std::map<int,J> previous;
  auto guard=[&](){
    if(!shield)return;
    const auto beganGuard=clockms();
    while(true){
      const auto scan=api("getEntities",{{"radius",24},{"types",types}});
      std::map<int,J> current;
      J threat;
      double nearest=1e9;
      for(const auto& e:scan.at("entities")){
        const auto& pos=e.at("pos");
        const int id=e.at("id");
        current[id]=pos;
        const std::array<double,3> offset={pos[0].get<double>()-feet[0]-.5,pos[1].get<double>()-feet[1]-1,pos[2].get<double>()-feet[2]-.5};
        // An unseen projectile has no velocity in the API. Face it for a second sample.
        // A stationary embedded arrow or a receding projectile must not stall construction.
        if(previous.count(id)){
          double closing=0;
          for(int i=0;i<3;i++)closing+=(previous.at(id)[i].get<double>()-pos[i].get<double>())*offset[i];
          if(closing<=0)continue;
        }
        const double dist=std::hypot(offset[0],offset[1],offset[2]);
        if(dist<nearest){nearest=dist;threat=pos;}
      }
      previous=std::move(current);
      if(threat.is_null())return;
      api("look",{{"x",threat[0]},{"y",threat[1]},{"z",threat[2]}});
      if(clockms()-beganGuard>=5000)throw Failure("unsafe_navigation","持续有弹射物来袭，已停在当前桥面",{{"pos",jp(feet)}});
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
  };
  try{
    auto posture=api("posture",{{"sneak",true},{"shield",shield}});
    if(!posture.value("sneaking",false)||(shield&&!posture.value("blocking",false)))
      throw Failure("unsafe_navigation","服务端未确认搭路姿态");
    while(feet!=goal){
      P next=feet;
      const int axis=std::abs(goal[0]-feet[0])>=std::abs(goal[2]-feet[2])?0:2;
      next[axis]+=goal[axis]>feet[axis]?1:-1;
      const P floor=add(next,{0,-1,0}),head=add(next,{0,1,0}),anchor=add(feet,{0,-1,0});
      observe({anchor,floor,next,head},true);
      if(!support(block(anchor))||!passable(block(next))||!passable(block(head)))
        throw Failure("unsafe_navigation","桥面起点缺少支撑，或前方净空不足",{{"pos",jp(next)}});
      if(!support(block(floor))){
        if(!air(block(floor)))throw Failure("unsafe_navigation","桥面无法放置垫块",{{"pos",jp(floor)}});
        const auto item=material.empty()?filler():material;
        guard();
        checkPosition(status(false));
        api("place",{{"item",item},{"pos",jp(floor)}});
        const auto actual=block(floor,true);
        if(name(actual)!=item||!support(actual))throw Failure("place_not_applied","下一格桥面未确认",{{"pos",jp(floor)}});
        placed++;
      }
      guard();
      checkPosition(status(false));
      feet=rawMove(next,true,feet);
    }
  }catch(...){try{api("posture",J::object());}catch(...){}throw;}
  api("posture",J::object());
  return {{"reached",true},{"pos",jp(feet)},{"placed",placed}};
}
}
