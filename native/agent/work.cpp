#include "engine.hpp"
namespace mc {

static std::string dropFor(std::string n){if(n=="stone")return "cobblestone";if(n=="deepslate")return "cobbled_deepslate";if(n.rfind("deepslate_",0)==0)n=n.substr(10);if(n=="iron_ore")return "raw_iron";if(n=="gold_ore")return "raw_gold";if(n=="copper_ore")return "raw_copper";if(n=="coal_ore")return "coal";if(n=="diamond_ore")return "diamond";if(n=="redstone_ore")return "redstone";if(n=="lapis_ore")return "lapis_lazuli";if(n=="emerald_ore")return "emerald";if(n=="quartz_ore")return "quartz";return n;}

static J inventoryBrief(const J& inv){
  auto countItem=[&](const std::string& item){int n=0;std::set<int> slots;auto addItem=[&](const J& x){if(!x.is_object()||name(x)!=item)return;int slot=x.value("slot",-1);if(slot<0||slots.insert(slot).second)n+=x.value("count",1);};for(const auto& x:inv.value("items",J::array()))addItem(x);for(auto key:{"held","offhand"})if(inv.contains(key))addItem(inv[key]);if(inv.contains("armor")&&inv["armor"].is_object())for(const auto& x:inv["armor"])addItem(x);return n;};
  auto best=[&](std::initializer_list<const char*> items){static const std::map<std::string,int> rank={{"wooden",1},{"golden",1},{"stone",2},{"iron",3},{"diamond",4},{"netherite",5}};std::string chosen="none";int level=0;for(auto raw:items){std::string item(raw);if(countItem(item)<1)continue;auto split=item.find('_');std::string tier=split==std::string::npos?item:item.substr(0,split);int r=rank.count(tier)?rank.at(tier):0;if(r>level){level=r;chosen=tier;}}return J{{"tier",chosen},{"level",level}};};
  J logs=J::object();int plankItems=0,planks=0,sticks=countItem("stick");for(auto kind:{"oak","spruce","birch","jungle","acacia","dark_oak","mangrove","cherry","pale_oak"}){int logN=countItem(std::string(kind)+"_log"),woodN=countItem(std::string(kind)+"_wood"),plankN=countItem(std::string(kind)+"_planks");logs[std::string(kind)+"_log"]=logN;logs[std::string(kind)+"_wood"]=woodN;plankItems+=plankN;planks+=plankN+4*(logN+woodN);}
  int coal=countItem("coal"),charcoal=countItem("charcoal"),ironIngot=countItem("iron_ingot"),iron=ironIngot+countItem("raw_iron")+countItem("iron_ore")+countItem("deepslate_iron_ore");int stone=countItem("cobblestone")+countItem("cobbled_deepslate")+countItem("stone")+countItem("deepslate");
  J equipped={{"mainHand",inv.value("held",J())},{"offHand",inv.value("offhand",J())},{"armor",inv.value("armor",J::object())}};
  J tools={{"pickaxe",best({"netherite_pickaxe","diamond_pickaxe","iron_pickaxe","stone_pickaxe","wooden_pickaxe","golden_pickaxe"})},{"axe",best({"netherite_axe","diamond_axe","iron_axe","stone_axe","wooden_axe","golden_axe"})},{"shovel",best({"netherite_shovel","diamond_shovel","iron_shovel","stone_shovel","wooden_shovel","golden_shovel"})},{"sword",best({"netherite_sword","diamond_sword","iron_sword","stone_sword","wooden_sword","golden_sword"})},{"hoe",best({"netherite_hoe","diamond_hoe","iron_hoe","stone_hoe","wooden_hoe","golden_hoe"})},{"helmet",best({"netherite_helmet","diamond_helmet","iron_helmet","chainmail_helmet","golden_helmet","turtle_helmet","leather_helmet"})},{"chestplate",best({"netherite_chestplate","diamond_chestplate","iron_chestplate","chainmail_chestplate","golden_chestplate","leather_chestplate"})},{"leggings",best({"netherite_leggings","diamond_leggings","iron_leggings","chainmail_leggings","golden_leggings","leather_leggings"})},{"boots",best({"netherite_boots","diamond_boots","iron_boots","chainmail_boots","golden_boots","leather_boots"})}};
  int diamondCredit=countItem("enchanting_table")>0?2:0;for(const auto& entry:std::map<std::string,int>{{"helmet",5},{"chestplate",8},{"leggings",7},{"boots",4},{"pickaxe",3},{"sword",2}})if(countItem("diamond_"+entry.first)>0||countItem("netherite_"+entry.first)>0)diamondCredit+=entry.second;
  J craftable={{"woodenPickaxeUpperBound",std::min(planks/3,sticks+planks/2)},{"stonePickaxeUpperBound",std::min(stone/3,sticks+planks/2)},{"ironPickaxeUpperBound",std::min(ironIngot/3,sticks+planks/2)},{"furnaceUpperBound",stone/8},{"torchUpperBound",coal+charcoal}};
  return {{"diamondBudget",{{"total",31},{"craftedCredit",diamondCredit},{"loose",countItem("diamond")},{"missing",std::max(0,31-diamondCredit-countItem("diamond"))}}},{"stone",{{"usableBlocks",stone},{"cobblestone",countItem("cobblestone")},{"cobbledDeepslate",countItem("cobbled_deepslate")}}},{"iron",{{"ingots",ironIngot},{"rawAndOre",iron-ironIngot},{"totalUnits",iron}}},{"wood",{{"logs",logs},{"planks",plankItems},{"sticks",sticks},{"plankEquivalentIncludingLogs",planks+sticks*2}}},{"coal",{{"coal",coal},{"charcoal",charcoal},{"fuelUnits",coal+charcoal}}},{"tools",tools},{"equipped",equipped},{"craftableUpperBounds",craftable},{"emptySlots",inv.value("empty_slots",-1)}};
}
static bool recoverable(const Failure& e){
  static const std::set<std::string> allowed={
    "path_not_found","navigation_failed","unreachable","no_path","stalled","not_loaded",
    "unsafe_excavation","unsafe_navigation","falling_block_risk","protected_workarea",
    "out_of_reach","out_of_range","not_visible","no_line_of_sight","no_progress",
    "no_support","occupied","place_failed","place_not_applied"
  };
  return allowed.count(e.code)>0;
}
static const std::vector<std::string> RUBBLE={"cobblestone","cobbled_deepslate","stone","deepslate","andesite","granite","diorite","tuff","smooth_basalt","basalt","blackstone","calcite","dirt","gravel","sand","red_sand","leaf_litter","wildflowers"};
J Engine::maintainMiningTools(J inv){
  if(blocksDug-toolMaintenanceAt<32)return inv;toolMaintenanceAt=blocksDug;
  auto remaining=[&](const std::string& item,int max){int n=0;for(const auto& stack:inv.value("items",J::array()))if(name(stack)==item)n=std::max(n,max-stack.value("durability_used",0));return n;};
  if(count(inv,"netherite_pickaxe"))return inv;
  bool diamondLow=remaining("diamond_pickaxe",1561)<160&&count(inv,"diamond")>=3;
  if(count(inv,"diamond_pickaxe")&&!diamondLow)return inv;
  bool stoneLow=remaining("stone_pickaxe",131)<16;
  int ingots=count(inv,"iron_ingot"),raw=count(inv,"raw_iron");
  bool ironLow=count(inv,"iron_pickaxe")<=1&&remaining("iron_pickaxe",250)<32&&ingots+raw>=3;
  if(!diamondLow&&!stoneLow&&!ironLow)return inv;
  P work=point(status()["pos"]);
  try{
    if(diamondLow){progress("mining_tool_supply",{{"item","diamond_pickaxe"},{"count",1},{"returnTo",jp(work)}});craft("diamond_pickaxe",1);inv=inventory();}
    if(!diamondLow&&ironLow){
      if(ingots<3){
        if(!count(inv,"furnace")){try{facility("furnace",J::object());}catch(const Failure& e){if(e.code!="missing_facility")throw;craft("furnace",1);}}
        progress("mining_tool_supply",{{"item","iron_pickaxe"},{"step","smelt"},{"returnTo",jp(work)}});
        workshop({{"mode","smelt"},{"item","raw_iron"},{"count",3-ingots}});
      }
      craft("iron_pickaxe",1);inv=inventory();
    }
    if(!diamondLow&&stoneLow){progress("mining_tool_supply",{{"item","stone_pickaxe"},{"count",2},{"returnTo",jp(work)}});craft("stone_pickaxe",2);inv=inventory();}
    if(point(status()["pos"])!=work)navigate(work,false);
    progress("mining_tools_ready",{{"returnTo",jp(work)},{"stonePickaxes",count(inv,"stone_pickaxe")},{"ironPickaxes",count(inv,"iron_pickaxe")}});
  }catch(const Failure& e){
    if(e.code=="dead"||e.code=="survival_priority"||e.code=="cancelled")throw;
    if(point(status()["pos"])!=work)navigate(work,false);
    progress("mining_tool_supply_warning",{{"code",e.code},{"message",e.what()},{"returnTo",jp(work)}});
  }
  return inventory();
}
J Engine::tidyMiningInventory(J inv){
  if(inv.value("empty_slots",36)>2||(inv.value("empty_slots",36)>0&&blocksDug-inventoryCleanupAt<8))return inv;
  inventoryCleanupAt=blocksDug;
  // Preserve mined resources by packing bulky mineral stacks before disposal.
  // A full bag must not be denied maintenance by the usual dig interval.
  P compactReturn=point(status()["pos"]);J packed=J::array();
  for(auto item:{"redstone","lapis_lazuli"}){
    int have=count(inv,item);if(have<128)continue;
    std::string product=std::string(item)=="redstone"?"redstone_block":"lapis_block";
    // The public server processes at most 64 recipe rounds per request.
    int amount=std::min(64,have/9);
    try{craft(product,amount,J(),false);inv=inventory();packed.push_back({{"item",item},{"blocks",amount}});}
    catch(const Failure& e){if(e.code=="dead"||e.code=="survival_priority"||e.code=="cancelled")throw;progress("mining_inventory_warning",{{"code",e.code},{"message",e.what()},{"item",item}});inv=inventory();}
  }
  if(!packed.empty()){reclaimWorkbench();if(point(status()["pos"])!=compactReturn)navigate(compactReturn,false);inv=inventory();progress("mining_inventory_compacted",{{"items",packed},{"emptySlots",inv.value("empty_slots",-1)},{"returnTo",jp(compactReturn)}});if(inv.value("empty_slots",36)>2)return inv;}
  // Keep a stack of reliable building blocks, preferring cobblestone. All
  // ores, tools, food, wood and equipment are outside this explicit list.
  int reserve=64;
  std::map<std::string,int> plan;
  for(const auto& item:RUBBLE){
    int have=count(inv,item),keep=0;
    if(!falling(J{{"name",item}})&&item!="leaf_litter"&&item!="wildflowers"){
      keep=std::min(reserve,have);reserve-=keep;
    }
    if(have>keep)plan[item]=have-keep;
  }
  if(plan.empty())return inv;
  try{discardAtPit(plan,true);}
  catch(const Failure& e){
    if(e.code=="dead"||e.code=="survival_priority"||e.code=="cancelled")throw;
    progress("mining_inventory_warning",{{"code",e.code},{"message",e.what()}});
  }
  return inventory();
}

J Engine::discardAtPit(const std::map<std::string,int>& plan,bool automatic){
  const auto initial=status();
  const P work=point(initial["pos"]);
  J removed=J::array();
  if(std::none_of(plan.begin(),plan.end(),[](const auto& entry){return entry.second>0;}))return removed;
  std::vector<P> candidates;
  for(P d:dirs)candidates.push_back(add(work,{8*d[0],0,8*d[2]}));
  const auto cells=state.value("traversedCells",J::object());
  for(auto it=cells.begin();it!=cells.end();++it){
    const auto prefix=dimension+":";
    if(it.key().rfind(prefix,0)!=0)continue;
    auto coords=J::parse(it.key().substr(prefix.size()),nullptr,false);
    if(!coords.is_array()||coords.size()!=3)continue;
    P p=point(coords);
    if(p[1]==work[1]&&distance(work,p)>=8&&distance(work,p)<=12&&
       std::find(candidates.begin(),candidates.end(),p)==candidates.end())candidates.push_back(p);
  }
  std::stable_sort(candidates.begin(),candidates.end(),[&](P a,P b){return distance(work,a)<distance(work,b);});
  bool turned=false;
  auto restore=[&](){
    if(point(status()["pos"])!=work)navigate(work,false);
    if(turned)api("look",{{"yaw",initial.value("yaw",0.0)},{"pitch",initial.value("pitch",0.0)}});
  };
  try{
    int attempts=0;
    for(P rim:candidates){
      if(!stand(rim))continue;
      if(++attempts>4)break;
      try{navigate(rim,false);}
      catch(const Failure& e){if(!recoverable(e))throw;restore();continue;}
      // Cut into the side of the passage. Its walking surface remains intact.
      P side=std::abs(rim[0]-work[0])>=std::abs(rim[2]-work[2])?P{0,0,1}:P{1,0,0};
      for(int sign:{1,-1}){
        const P mouth=add(rim,{side[0]*sign,0,side[2]*sign});
        if(recordedPassage(mouth)||trialChamberMarker(mouth))continue;
        const P base=add(mouth,{0,-3,0});
        std::vector<P> cuts,checks{base,add(mouth,{0,2,0})};
        for(int dy:{1,0,-1,-2}){
          P q=add(mouth,{0,dy,0});cuts.push_back(q);checks.push_back(q);
          for(P d:dirs)checks.push_back(add(q,d));
        }
        observe(checks,true);
        if(!support(block(base))||falling(block(add(mouth,{0,2,0}))))continue;
        if(std::any_of(checks.begin(),checks.end(),[&](P q){auto b=block(q);return liquid(b)||name(b).empty()||name(b)=="void_air";}))continue;
        if(std::any_of(cuts.begin(),cuts.end(),[&](P q){
          auto b=block(q);return protectedAt(q)||(!air(b)&&(!terrain(b)||important(b)||falling(b)||ends(name(b),"_ore")||!b.value("diggable",true)));
        }))continue;
        bool enclosed=true;
        for(P d:dirs)if(!support(block(add(add(mouth,{0,-2,0}),d))))enclosed=false;
        if(!enclosed)continue;
        for(P q:cuts)if(!air(block(q,true)))dig(q,false,false,false);
        if(point(status()["pos"])!=rim)navigate(rim,false);
        api("look",{{"x",mouth[0]+0.5},{"y",mouth[1]-0.5},{"z",mouth[2]+0.5}});
        turned=true;
        auto inv=inventory();
        std::map<std::string,int> remaining;
        for(const auto& [item,requested]:plan){
          int before=count(inv,item),amount=std::min(before,requested);
          if(amount<=0)continue;
          api("drop",{{"item",item},{"count",amount}});
          inv=inventory();
          if(before-count(inv,item)<amount)throw Failure("drop_incomplete","投掷后背包数量未按预期减少",{{"item",item}});
          remaining[item]=before-amount;
          removed.push_back({{"item",item},{"removed",before-count(inv,item)}});
          if(automatic&&inv.value("empty_slots",0)>=6)break;
        }
        restore();turned=false;
        inv=inventory();
        for(const auto& [item,limit]:remaining)if(count(inv,item)>limit)
          throw Failure("drop_incomplete","返回工作面后检测到丢弃物重新入包",{{"item",item}});
        progress(automatic?"mining_inventory_maintenance":"discard_complete",{{"items",removed},{"emptySlots",inv.value("empty_slots",-1)},{"disposal",jp(rim)},{"pit",jp(mouth)},{"returnTo",jp(work)}});
        return removed;
      }
      restore();
    }
    throw Failure("disposal_site_unavailable","没有找到距工作面至少 8 格且能挖侧坑的落脚点");
  }catch(const Failure& e){
    if(e.code!="dead"&&e.code!="survival_priority"&&e.code!="cancelled")restore();
    throw;
  }
}
J Engine::gather(const J& p,bool wood){
  if(wood)return harvestTrees(p);
  std::vector<std::string> types=wood?std::vector<std::string>{"oak_log","birch_log","spruce_log","jungle_log","acacia_log","dark_oak_log","mangrove_log","cherry_log","pale_oak_log"}:std::vector<std::string>{"iron_ore","deepslate_iron_ore"};
  if(p.contains("types"))types=p["types"].get<std::vector<std::string>>();if(types.empty()||types.size()>24)throw Failure("bad_args","采集种类数量不符");for(auto n:types)if(wood?!ends(n,"_log"):!ends(n,"_ore")&&!std::set<std::string>{"stone","cobblestone","deepslate","cobbled_deepslate"}.count(n))throw Failure("bad_args","采集脚本仅允许原木、矿石或明确指定的石料");
  int target=p.value("targetCount",wood?32:16);if(target<1||target>256)throw Failure("bad_args","背包总目标须在1到256之间");int radius=std::clamp(p.value("radius",24),4,64);int explore=std::clamp(p.value("exploreSteps",6),0,16);
  const bool localSearch=p.value("localSearch",false);
  std::set<std::string> drops;for(auto n:types)drops.insert(dropFor(n));auto total=[&](){
    auto inv=inventory();int sum=0;bool room=false;
    auto inspect=[&](){sum=0;room=inv.value("empty_slots",1)>0;for(auto n:drops){sum+=count(inv,n);for(auto item:inv.value("items",J::array()))if(name(item)==n&&item.value("count",64)<64)room=true;}};inspect();
    // Do not compact the very resource whose already-reached total ends this
    // job, or perform bag maintenance when its target stack still has room.
    if(sum<target&&!room){inv=tidyMiningInventory(inv);inspect();if(sum<target&&!room)throw Failure("inventory_full","目标物品既无空位也无可叠加空间，已尝试本地清槽");}return sum;
  };
  int current=total(),mined=0,explored=0;const int initialCount=current;P origin=point(status()["pos"]);std::set<P> rejected,visited{origin},oreVisited;J failures=J::array();long long lastDig=clockms();double perBlock=2000;
  const std::array<P,6> oreFaces={P{1,0,0},P{-1,0,0},P{0,1,0},P{0,-1,0},P{0,0,1},P{0,0,-1}};
  auto harvestConnectedOre=[&](P seed){
    const std::string kind=name(block(seed,true));std::queue<P> vein;vein.push(seed);oreVisited.insert(seed);int harvested=0;
    while(!vein.empty()){
      P pos=vein.front();vein.pop();auto live=block(pos,true);if(name(live)!=kind||!ends(name(live),"_ore")||!live.value("diggable",true))continue;
      auto feet=point(status()["pos"]);if(!localSearch&&distance(feet,pos)>8.5)approach(pos);harvestOre(pos);harvested++;mined++;
      std::vector<P> neighbors;for(P face:oreFaces)neighbors.push_back(add(pos,face));observe(neighbors,true);
      for(P neighbor:neighbors){auto adjacent=block(neighbor);const std::string adjacentName=name(adjacent);if(adjacentName!=kind||oreVisited.count(neighbor)||protectedAt(neighbor))continue;
        // Finish this exact connected vein before returning to target counting.
        oreVisited.insert(neighbor);vein.push(neighbor);
      }
    }
    return harvested;
  };
  progress("gather",{{"currentCount",current},{"targetCount",target},{"workCompleted",0},{"workTotal",std::max(0,target-initialCount)}});
  while(current<target){
    auto s=status();P feet=point(s["pos"]);auto found=api("findBlocks",{{"types",types},{"radius",radius},{"limit",64}});auto blocks=found.value("blocks",J::array());if(!blocks.is_array())throw Failure("protocol_error","带 types 的 find_blocks 必须返回方块列表");
    std::vector<J> candidates;for(auto b:blocks)if(b.contains("pos")&&!rejected.count(point(b["pos"]))&&!protectedAt(point(b["pos"])))candidates.push_back(b);
    std::sort(candidates.begin(),candidates.end(),[&](const J&a,const J&b){return distance(feet,point(a["pos"]))<distance(feet,point(b["pos"]));});bool worked=false;
    int attempted=0;
    for(auto b:candidates){P pos=point(b["pos"]);try{
      if(localSearch&&attempted++>=6)break;
      auto live=block(pos,true);if(std::find(types.begin(),types.end(),name(live))==types.end()){rejected.insert(pos);continue;}
      if(ends(name(live),"_ore")){
        int veinBlocks=harvestConnectedOre(pos);if(veinBlocks==0){rejected.insert(pos);continue;}
      }else{
        approachHarvest(pos);
        const auto product=dropFor(name(live));
        const int before=count(inventory(),product);
        tool(false,name(live));
        dig(pos,true,false,false);
        collectHarvestDrop(pos,product,before);
      }
      if(!ends(name(live),"_ore"))mined++;worked=true;
      current=total();perBlock=perBlock*.6+(clockms()-lastDig)*.4;lastDig=clockms();
      progress("gather",{{"currentCount",current},{"targetCount",target},{"mined",mined},{"workCompleted",std::max(0,current-initialCount)},{"workTotal",std::max(0,target-initialCount)},{"remainingMs",std::max(0.0,(target-current)*perBlock)},{"nearEnd",(target-current)*perBlock<=4000},{"failures",failures}});break;
    }catch(const Failure&e){if(!recoverable(e))throw;rejected.insert(pos);failures.push_back({{"pos",jp(pos)},{"code",e.code}});if(failures.size()>8)failures.erase(failures.begin());}}
    if(worked)continue;
    if(explored++>=explore)throw Failure("resource_unavailable","目标资源不可安全触及；已停止局部探索",{{"currentCount",current},{"targetCount",target},{"mined",mined},{"rejected",failures},{"pos",status()["pos"]}});
    if(!exploreResourceGround(origin,visited))throw Failure("resource_unavailable","没有目标资源或安全的中距探索位置",{{"currentCount",current},{"mined",mined},{"rejected",failures},{"pos",status()["pos"]}});
  }
  progress("finished",{{"currentCount",current},{"targetCount",target},{"mined",mined},{"remainingMs",0}});return {{"currentCount",current},{"targetCount",target},{"mined",mined}};
}
J Engine::fishbone(const J& p){
  auto initialStatus=status(false);
  if(p.value("laneId",std::string())=="first-iron"&&p.contains("ironTarget")){
    const int goal=std::clamp(p.at("ironTarget").get<int>(),1,3);
    P feet=point(initialStatus["pos"]),heading=direction(p);
    auto& drift=state["firstIronDrift"];
    if(drift.is_object()&&drift.value("dimension",std::string())==dimension&&drift.value("end",J())==jp(feet))
      heading=point(drift.at("direction"));
    int advanced=0;
    while(count(inventory(),"raw_iron")<goal&&advanced<6){
      bool moved=false;
      for(P d:{heading,P{-heading[2],0,heading[0]},P{heading[2],0,-heading[0]},P{-heading[0],0,-heading[2]}}){
        const P next=add(feet,d),head=add(next,{0,1,0});
        // The structure check and both cuts read overlapping cells. Feed
        // them one shared snapshot before making any world changes.
        std::vector<P> probes={next,head,add(next,{0,-1,0}),add(next,{0,2,0})};
        for(P side:dirs)for(int dy=-1;dy<=1;dy++)probes.push_back(add(add(next,side),{0,dy,0}));
        observe(probes,true);
        if((passable(block(next))&&passable(block(head)))||!support(block(add(next,{0,-1,0})))||trialChamberMarker(next))continue;
        try{corridor(next,"",false,true,true,feet);}
        catch(const Failure& e){if(e.code!="open_space_ahead"&&e.code!="unsafe_excavation"&&e.code!="unsafe_navigation"&&e.code!="falling_block_risk")throw;if(point(status()["pos"])!=feet)throw;continue;}
        feet=next;heading=d;moved=true;++advanced;
        drift={{"dimension",dimension},{"end",jp(feet)},{"direction",jp(d)}};save();
        progress("first_iron_drift",{{"completed",advanced},{"pos",jp(feet)}});
        break;
      }
      if(!moved)throw Failure("mine_entry_unavailable","当前落脚点四周没有可安全开挖的找铁工作面",{{"pos",jp(feet)}});
    }
    return {{"stopReason",count(inventory(),"raw_iron")>=goal?"target_reached":"lane_complete"},{"completed",advanced},{"pos",jp(feet)}};
  }
  const auto initialInventory=inventory();
  const bool canExploreCaves=hasCaveArmor(initialInventory);
  const bool avoidCaves=p.value("avoidCaves",true)&&!canExploreCaves;
  const std::set<std::string> allowedStops={"lane_complete","danger","no_tool","inventory_full"};std::set<std::string> stopWhen={"lane_complete","danger","no_tool","inventory_full"};
  if(p.contains("stopWhen")){if(!p["stopWhen"].is_array()||p["stopWhen"].empty())throw Failure("bad_args","stopWhen 必须是非空退出条件数组");stopWhen.clear();for(const auto& x:p["stopWhen"]){if(!x.is_string()||!allowedStops.count(x.get<std::string>()))throw Failure("bad_args","鱼骨退出条件只支持 lane_complete/danger/no_tool/inventory_full");stopWhen.insert(x.get<std::string>());}stopWhen.insert("danger");stopWhen.insert("no_tool");stopWhen.insert("inventory_full");}
  P origin=point(initialStatus["pos"]),v{};std::string lane=p.value("laneId",p.value("anchor",std::string("1"))),label="fishbone:"+lane;int length=std::clamp(p.value("length",512),1,512),branch=std::clamp(p.value("branchLength",12),1,32),every=std::clamp(p.value("branchEvery",3),2,10),startDug=blocksDug,done=0;std::string stopReason;
  // The default lane number is reused by planners on different mining levels.
  // Keep explicit named lanes and the original default checkpoint intact.
  const bool defaultLane=lane=="1";
  auto& routes=state["fishboneRoutes"];
  if(defaultLane&&routes.contains(label)){
    const auto& original=routes.at(label);
    if(original.is_object()&&original.contains("origin")&&
       (original.value("dimension",dimension)!=dimension||std::abs(point(original.at("origin"))[1]-origin[1])>2)){
      lane="1-"+dimension+"-y"+std::to_string(origin[1]);
      label="fishbone:"+lane;
    }
  }
  for(auto it=routes.begin();it!=routes.end();++it){
    const auto& route=it.value();
    if(!route.is_object()||route.value("dimension",dimension)!=dimension)continue;
    const auto detour=route.value("caveDetour",J());
    if(!detour.is_object()||!detour.value("active",false))continue;
    if(defaultLane&&it.key()!=label&&detour.contains("checkpoint")&&distance(point(detour.at("checkpoint")),origin)>12)continue;
    label=it.key();lane=route.value("laneId",label.substr(9));break;
  }
  bool diamondSession=false;
  if(!stateFile.empty()){std::ifstream in(std::filesystem::path(stateFile).parent_path()/"debug-session.json");if(in.good())try{J session;in>>session;diamondSession=session.value("active",false)&&session.value("deadline",0LL)>wallms()&&session.value("goal",std::string())=="tactical-then-diamond-armor-portal";}catch(const J::exception&){} }
  auto armorMaterialsReady=[&](const J& inv){
    if(!diamondSession)return false;int required=0;
    for(const auto& part:std::vector<std::pair<std::string,int>>{{"helmet",5},{"chestplate",8},{"leggings",7},{"boots",4}}){bool owned=count(inv,"diamond_"+part.first)>0||count(inv,"netherite_"+part.first)>0;for(const auto& worn:inv.value("armor",J::object()))if(worn.is_object()&&(name(worn)=="diamond_"+part.first||name(worn)=="netherite_"+part.first))owned=true;if(!owned)required+=part.second;}
    if(required==0)return false;
    if(!count(inv,"diamond_pickaxe")&&!count(inv,"netherite_pickaxe"))required+=3;
    if(count(inv,"diamond")<required)return false;
    progress("mining_goal_ready",{{"goal","diamond_armor"},{"availableDiamonds",count(inv,"diamond")},{"requiredDiamonds",required},{"laneId",lane}});return true;
  };
  // Reuse observations only within an unchanged step. A slow read-only scan
  // can also outlive an observation, even without a bot action.
  constexpr int maxObservationAgeMs=1000;
  int statusOp=-1,inventoryOp=-1,checkedOp=-1;
  long long statusAt=0,inventoryAt=0,checkedAt=0;
  J liveStatus,liveInventory;
  auto fresh=[&](int op,long long at){return op==operations&&clockms()-at<maxObservationAgeMs;};
  auto stepStatus=[&]() -> const J& {
    if(!fresh(statusOp,statusAt)){
      liveStatus=status();statusOp=operations;statusAt=clockms();
    }
    return liveStatus;
  };
  auto stepInventory=[&]() -> const J& {
    if(!fresh(inventoryOp,inventoryAt)){
      liveInventory=inventory();inventoryOp=operations;inventoryAt=clockms();
    }
    return liveInventory;
  };
  auto terminated=[&](){
    if(!stopReason.empty())return true;
    if(fresh(checkedOp,checkedAt)&&fresh(statusOp,statusAt)&&fresh(inventoryOp,inventoryAt))return false;
    try{stepStatus();}
    catch(const Failure& e){if(e.code=="dead"||e.code=="not_ready"||e.code=="survival_priority"){stopReason="danger";return true;}throw;}
    auto inv=stepInventory();
    if(armorMaterialsReady(inv)){stopReason="target_reached";return true;}
    inv=tidyMiningInventory(inv);
    if(inv.value("empty_slots",1)>0)inv=maintainMiningTools(inv);
    if(inv.value("empty_slots",1)<=0){stopReason="inventory_full";return true;}
    bool hasPick=false;
    for(auto tier:{"netherite","diamond","iron","stone","wooden","golden"})
      if(count(inv,std::string(tier)+"_pickaxe")>0)hasPick=true;
    if(!hasPick){stopReason="no_tool";return true;}
    checkedOp=operations;checkedAt=clockms();
    return false;
  };
  if(state["fishboneRoutes"].contains(label)&&state["fishboneRoutes"][label].is_object())v=point(state["fishboneRoutes"][label].value("direction",J::array()));else if(p.contains("direction"))v=direction(p);else {double yaw=initialStatus.value("yaw",0.0);v={int(std::lround(-std::sin(yaw))),0,int(std::lround(std::cos(yaw)))};if(std::abs(v[0])+std::abs(v[2])!=1)v={0,0,1};}
  static const std::vector<std::string> oreDrops={"coal","raw_iron","raw_copper","raw_gold","redstone","lapis_lazuli","diamond","emerald","quartz"};
  auto oreCount=[&](const J& inv){int sum=9*(count(inv,"redstone_block")+count(inv,"lapis_block"));for(const auto& name:oreDrops)sum+=count(inv,name);return sum;};
  const int startingOreCount=oreCount(initialInventory);
  auto oreMined=[&](){return std::max(0,oreCount(stepInventory())-startingOreCount);};
  auto needsMore=[&](){return !terminated();};

  auto& saved=state["fishboneRoutes"][label];const bool same=saved.is_object()&&saved.value("dimension",dimension)==dimension&&saved.value("direction",jp(v))==jp(v);
  // Before any lane cell has been excavated, its origin is provisional.
  // A caller moving to a new rock face must not get dragged back to an old
  // zero-progress cave-edge checkpoint. Committed lanes never move or turn.
  const auto previousDetour=same?saved.value("caveDetour",J()):J();
  const bool resumingCave=previousDetour.is_object()&&previousDetour.value("active",false);
  if(!same){saved={{"laneId",lane},{"dimension",dimension},{"origin",jp(origin)},{"end",jp(origin)},{"direction",jp(v)},{"length",length},{"branchLength",branch},{"branchEvery",every},{"phase","main"},{"mainStep",0},{"branchHub",every},{"branchSign",0},{"branchStep",0},{"branches",J::array()}};save();}
  if(!saved.contains("layoutVersion")){
    if(same&&lane=="1"&&saved.value("length",0)==512&&saved.value("branchEvery",0)==3&&
       saved.value("branchLength",0)==8&&saved.value("phase",std::string())!="complete")
      saved["branchLength"]=branch;
    saved["layoutVersion"]=2;
    save();
  }
  if(resumingCave&&!terminated())exploreMiningCave(point(previousDetour["checkpoint"]),saved["caveDetour"],label);
  if(!terminated()&&saved.value("mainStep",0)==0&&!saved.value("mainFinished",false)&&saved.value("branches",J::array()).empty()){
    auto entryWorks=[&](P start,P d){
      P next=add(start,d);observe({add(next,{0,-1,0}),next,add(next,{0,1,0})},true);
      if(!support(block(add(next,{0,-1,0})))||protectedAt(next)||protectedAt(add(next,{0,1,0})))return false;
      for(P q:{next,add(next,{0,1,0})})if(!air(block(q))&&(!terrain(block(q))||important(block(q))))return false;
      if(air(block(next))&&air(block(add(next,{0,1,0}))))return false;
      return !avoidCaves||!exposedAhead(next,d);
    };
    const auto live=status();
    const P current=point(live["pos"]);P selected=origin;P selectedDir=v;bool found=false;
    if(canExploreCaves&&!resumingCave&&live.value("sky_light",J())!=15&&!trialChamberMarker(current))
      exploreMiningCave(current,saved["caveDetour"],label);
    std::vector<P> starts{current};if(same&&point(saved["origin"])!=current)starts.push_back(point(saved["origin"]));
    for(P start:starts){if(!stand(start))continue;std::vector<P> choices{v};for(P d:dirs)if(d!=v)choices.push_back(d);
      for(P d:choices)if(entryWorks(start,d)){selected=start;selectedDir=d;found=true;break;}if(found)break;
    }
    if(!found)throw Failure("mine_entry_unavailable","附近四向均没有适合起矿道的实心岩壁；先移动到岩壁边，未开挖或改写已施工矿道",{{"laneId",lane},{"position",jp(current)}});
    if(selected!=current)navigate(selected,false);origin=selected;v=selectedDir;
    saved["origin"]=jp(origin);saved["end"]=jp(origin);saved["direction"]=jp(v);saved["phase"]="main";saved.erase("lastPos");saved["entryVerifiedAt"]=wallms();save();
    progress("fishbone_entry",{{"laneId",lane},{"origin",jp(origin)},{"direction",jp(v)}});
  }
  P side={-v[2],0,v[0]};
  origin=point(saved["origin"]);P mainEnd=point(saved["end"]);int mainStep=saved.value("mainStep",0),branchHub=saved.value("branchHub",every),branchSign=saved.value("branchSign",0),branchStep=saved.value("branchStep",0);std::string phase=saved.value("phase",std::string("main"));
  length=std::clamp(saved.value("length",length),1,512);branch=std::clamp(saved.value("branchLength",branch),1,32);every=std::clamp(saved.value("branchEvery",every),2,10);
  auto completedWork=[&](){int n=mainStep;for(const auto& b:saved.value("branches",J::array()))if(b.contains("hub")&&b.contains("end"))n+=std::min(branch,int(std::lround(distance(point(b["hub"]),point(b["end"])))));return n;};
  const int initialWork=completedWork();
  auto localBoundary=[&](const Failure& e){return std::set<std::string>{"open_space_ahead","unsafe_excavation","falling_block_risk","unsafe_navigation","protected_workarea","trial_chamber_boundary"}.count(e.code)>0;};
  const auto continueLane=[&](P next){corridor(next,"",!avoidCaves,true,false,point(stepStatus()["pos"]));};
  auto timedProgress=[&](std::string phase,J fields){int mainLength=saved.value("mainFinished",false)?mainStep:length;fields["workCompleted"]=std::max(0,completedWork()-initialWork);fields["workTotal"]=std::max(0,mainLength+2*(mainLength/every)*branch-initialWork);fields["mainStep"]=mainStep;fields["dimension"]=dimension;progress(phase,fields);};
  timedProgress("fishbone_layout",{{"laneId",lane},{"origin",jp(origin)},{"end",jp(mainEnd)},{"direction",jp(v)},{"resumeParams",{{"laneId",lane},{"direction",jp(v)}}}});
  auto exploreDetour=[&](P checkpoint){
    auto& detour=saved["caveDetour"];
    if(canExploreCaves||(detour.is_object()&&detour.value("active",false)))
      exploreMiningCave(checkpoint,detour,"fishbone:"+lane);
  };
  bool swept=false;P lastSweep{};int sweptAt=-1;
  auto sweepNearby=[&](P returnTo){
    if((swept&&lastSweep==returnTo&&sweptAt==blocksDug)||terminated())return;
    if(point(stepStatus()["pos"])!=returnTo)restoreMiningPosition(returnTo);
    exploreDetour(returnTo);
    const auto& current=stepStatus();
    illuminate(returnTo,v,current,fresh(inventoryOp,inventoryAt)?&liveInventory:nullptr);
    swept=true;lastSweep=returnTo;sweptAt=blocksDug;
  };
  sweepNearby(saved.contains("lastPos")?point(saved["lastPos"]):mainEnd);
  // Complete a recorded stretch and its branches before extending the same
  // axis. A 512-cell trunk alone consumes many tools without exposing sides.
  while(needsMore()){
  const bool resumeBranches=saved.value("phase",std::string("main"))=="branches"||(mainStep>=32&&branchHub<=mainStep);
  const int stretchEnd=resumeBranches?mainStep:std::min(length,((mainStep/32)+1)*32);
  for(int i=mainStep+1;!saved.value("mainFinished",false)&&i<=stretchEnd&&needsMore();i++){
    P hub=add(origin,{v[0]*i,0,v[2]*i});if(point(stepStatus()["pos"])!=mainEnd)navigate(mainEnd);sweepNearby(mainEnd);if(!needsMore())break;
    try{continueLane(hub);}catch(const Failure&e){
      if(localBoundary(e)){
        saved["mainFinished"]=true;saved["mainBlocked"]={{"code",e.code},{"pos",jp(hub)},{"details",e.details},{"at",wallms()}};saved["phase"]="branches";save();
        restoreMiningPosition(mainEnd);
        timedProgress("fishbone_main_boundary",{{"laneId",lane},{"end",jp(mainEnd)},{"blockedAt",jp(hub)},{"reason",e.code}});break;
      }
      if((e.code=="survival_priority"&&stopWhen.count("danger"))||(e.code=="missing_tool"&&stopWhen.count("no_tool"))){stopReason=e.code=="missing_tool"?"no_tool":"danger";break;}throw;
    }
    mainEnd=hub;mainStep=i;saved["end"]=jp(mainEnd);saved["mainStep"]=mainStep;saved["phase"]="main";done++;
    saved["lastPos"]=jp(mainEnd);save();timedProgress("fishbone_main",{{"completed",done},{"total",length},{"origin",jp(origin)},{"end",jp(mainEnd)},{"laneId",lane},{"direction",jp(v)},{"blocksDug",blocksDug-startDug},{"oresCollected",oreMined()}});
    sweepNearby(mainEnd);
  }
  if(mainStep>=length)saved["mainFinished"]=true;
  if(needsMore()&&branchHub<=mainStep){
    saved["phase"]="branches";save();
    for(int h=branchHub;h<=mainStep&&needsMore();h+=every){
      P hub=add(origin,{v[0]*h,0,v[2]*h});if(point(status(false)["pos"])!=hub)navigate(hub);sweepNearby(hub);
      if(!needsMore())break;
      for(int si=branchSign;si<2&&needsMore();si++){
        int sign=si==0?-1:1;P branchEnd=add(hub,{side[0]*branchStep*sign,0,side[2]*branchStep*sign});
        J* record=nullptr;for(auto& entry:saved["branches"])if(entry.value("hub",J())==jp(hub)&&entry.value("sign",0)==sign){record=&entry;break;}
        if(!record){saved["branches"].push_back({{"hub",jp(hub)},{"end",jp(branchEnd)},{"sign",sign}});record=&saved["branches"].back();}
        if(!record->value("complete",false)){
          if(point(status(false)["pos"])!=branchEnd)navigate(branchEnd);
          for(int step=branchStep+1;step<=branch&&needsMore();step++){
            sweepNearby(branchEnd);if(!needsMore())break;P next=add(hub,{side[0]*step*sign,0,side[2]*step*sign});
            try{continueLane(next);}catch(const Failure&e){
              if(localBoundary(e)){
                (*record)["complete"]=true;(*record)["blocked"]={{"code",e.code},{"pos",jp(next)},{"details",e.details},{"at",wallms()}};save();
                restoreMiningPosition(branchEnd);
                timedProgress("fishbone_branch_boundary",{{"laneId",lane},{"hub",jp(hub)},{"end",jp(branchEnd)},{"blockedAt",jp(next)},{"reason",e.code}});break;
              }
              if((e.code=="survival_priority"&&stopWhen.count("danger"))||(e.code=="missing_tool"&&stopWhen.count("no_tool"))){stopReason=e.code=="missing_tool"?"no_tool":"danger";break;}throw;
            }
            branchEnd=next;branchStep=step;(*record)["end"]=jp(branchEnd);if(step>=branch)(*record)["complete"]=true;
            saved["lastPos"]=jp(branchEnd);saved["branchHub"]=h;saved["branchSign"]=si;saved["branchStep"]=step;save();sweepNearby(branchEnd);
            timedProgress("fishbone_branch",{{"hub",jp(hub)},{"end",jp(branchEnd)},{"laneId",lane},{"direction",jp(v)},{"blocksDug",blocksDug-startDug},{"oresCollected",oreMined()}});
          }
        }
        if(!stopReason.empty())break;
        branchStep=0;saved["branchStep"]=0;saved["branchSign"]=si+1;save();
        if(needsMore()){if(point(status(false)["pos"])!=hub)navigate(hub);saved["lastPos"]=jp(hub);save();sweepNearby(hub);}
      }
      if(!stopReason.empty())break;branchSign=0;branchHub=h+every;saved["branchSign"]=0;saved["branchHub"]=branchHub;save();
    }
  }
  if(!needsMore()||(saved.value("mainFinished",false)&&branchHub>mainStep))break;
  saved["phase"]="main";save();
  }
  P endpoint=saved.contains("lastPos")?point(saved["lastPos"]):mainEnd;if(stopReason=="target_reached")restoreMiningPosition(endpoint);state["anchors"][label+":origin"]={{"pos",jp(origin)},{"dimension",dimension},{"verifiedAt",wallms()}};state["anchors"][label+":end"]={{"pos",jp(mainEnd)},{"dimension",dimension},{"verifiedAt",wallms()}};saved["lastPos"]=jp(endpoint);const bool laneComplete=saved.value("mainFinished",false)&&saved.value("branchHub",branchHub)>mainStep;if(laneComplete)saved["phase"]="complete";save();inventoryOp=-1;if(stopReason.empty())stopReason=laneComplete?"lane_complete":"resume_required";return {{"laneId",lane},{"completed",done},{"origin",jp(origin)},{"mainEnd",jp(mainEnd)},{"currentPos",jp(endpoint)},{"oresCollected",oreMined()},{"targetReached",laneComplete},{"stopReason",stopReason},{"route",saved}};
}
J Engine::collectSeeds(const J& p){
  const int initial=count(inventory(),"wheat_seeds");
  if(initial>0)return {{"seeds",initial},{"grassBroken",0},{"stopReason","seed_already_owned"}};
  const int maxGrass=std::clamp(p.value("maxGrass",12),1,12);
  const int radius=std::clamp(p.value("radius",10),1,10);
  auto found=api("findBlocks",{{"types",J::array({"short_grass","tall_grass"})},{"radius",radius},{"limit",64}});
  const auto blocks=found.value("blocks",J::array());
  if(!blocks.is_array())throw Failure("protocol_error","找草接口没有返回方块列表");
  int broken=0;
  for(const auto& entry:blocks){
    if(broken>=maxGrass)break;
    if(!entry.contains("pos")||!entry["pos"].is_array())continue;
    const P target=point(entry["pos"]);auto plant=block(target,true);const auto n=name(plant);
    if(n!="short_grass"&&n!="tall_grass")continue;
    const auto here=point(status()["pos"]);
    if(distance(here,target)>4.5)approach(target);
    if(name(block(target,true))!=n)continue;
    dig(target,true,false,false);broken++;
    const int seeds=count(inventory(),"wheat_seeds");
    progress("seed_grass_broken",{{"pos",jp(target)},{"grassBroken",broken},{"seeds",seeds}});
    if(seeds>0)return {{"seeds",seeds},{"grassBroken",broken},{"stopReason","seed_acquired"}};
  }
  const int seeds=count(inventory(),"wheat_seeds");
  const auto searchPos=point(status()["pos"]);state["earlyGameSeedSearchAt"]=wallms();state["earlyGameSeedSearchPos"]=jp(searchPos);save();
  return {{"seeds",seeds},{"grassBroken",broken},{"stopReason",broken?"search_limit":"no_grass_nearby"}};
}
J Engine::run(std::string job,const J& p){
  if(!p.is_object())throw Failure("bad_args","脚本参数必须为对象");progress("starting",{{"job",job}});
  if(job=="inventory_brief")return inventoryBrief(p.value("inventory",J::object()));
  if(job=="inspect_state"){
    if(p.value("exposedDebris",false))
      return api("findBlocks",{{"types",{"ancient_debris"}},{"radius",64},{"limit",64}});
    if(p.contains("positions")){
      const auto points=p.at("positions").get<std::vector<P>>();
      if(points.size()>512)throw Failure("bad_args","一次地形探测最多512格");
      observe(points,true);J cells=J::array();
      for(P q:points)cells.push_back({{"pos",jp(q)},{"block",name(block(q))}});
      return {{"cells",cells}};
    }
    if(p.value("husbandry",false)){
      return api("getEntities",{{"radius",96},{"types",{"sheep","chicken","cow","pig","bee","rabbit","goat"}}});
    }
    if(p.value("fishingSurvey",false)){
      return {{"water",api("findBlocks",{{"types",{"water"}},{"radius",64},{"limit",12}})},
              {"cobweb",api("findBlocks",{{"types",{"cobweb"}},{"radius",64},{"limit",4}})},
              {"spiders",api("getEntities",{{"types",{"spider","cave_spider"}},{"radius",96}})}};
    }
    return state;
  }
  if(job=="collect_seeds")return collectSeeds(p);
  if(job=="interact"){
    const std::string item=p.value("item",std::string());
    if(item=="fishing_rod"){
      const P water=point(p.at("pos"));
      if(name(block(water,true))!="water")throw Failure("invalid_fishing_target","抛竿目标需要是水面方块");
      return api("useItem",{{"item",item},{"target",{{"pos",jp(water)}}},{"timeout",30000}});
    }
    if(item=="bucket"&&p.value("fillFrom",std::string())=="lava")return fillLavaBucket(point(p.at("pos")));
    if(item=="wooden_hoe"){
      if(!p.contains("pos"))throw Failure("bad_args","木锄耕地需要目标坐标");
      const P soil=point(p["pos"]), above{soil[0],soil[1]+1,soil[2]};
      const auto liveSoil=block(soil,true), liveAbove=block(above,true);
      const std::string soilName=name(liveSoil), aboveName=name(liveAbove);
      static const std::set<std::string> tillable={"grass_block","dirt","coarse_dirt","rooted_dirt"};
      if(!tillable.count(soilName))throw Failure("invalid_till_target","耕地目标已不是可耕土块",{{"pos",jp(soil)},{"block",soilName}});
      if(aboveName!="air")throw Failure("covered_till_target","耕地目标上方被方块覆盖，跳过耕地",{{"pos",jp(soil)},{"above",aboveName}});
      if(state.value("earlyGameTillAttempted",false))throw Failure("till_already_attempted","开局耕地已尝试过一次，拒绝再次耕作",{{"pos",state.value("earlyGameTillPos",J())}});
      if(count(inventory(),"wooden_hoe")<1)throw Failure("missing_item","背包中没有木锄，跳过耕地");
      state["earlyGameTillAttempted"]=true;state["earlyGameTillPos"]=jp(soil);save();
      J request=p;request["x"]=soil[0];request["y"]=soil[1];request["z"]=soil[2];request.erase("pos");
      J result=api("interact",request);
      const auto after=block(soil,true);
      if(name(after)!="farmland")throw Failure("till_not_applied","右键后未确认土块变成耕地",{{"pos",jp(soil)},{"block",name(after)}});
      state["earlyGameTillDone"]=true;save();
      return result;
    }
    if(item=="wheat_seeds"){
      if(!p.contains("pos"))throw Failure("bad_args","播种需要耕地坐标");
      const P soil=point(p["pos"]), above{soil[0],soil[1]+1,soil[2]};
      const auto liveSoil=block(soil,true), liveAbove=block(above,true);
      if(name(liveSoil)!="farmland")throw Failure("invalid_plant_target","目标格已不是耕地",{{"pos",jp(soil)},{"block",name(liveSoil)}});
      if(name(liveAbove)!="air")throw Failure("covered_plant_target","耕地上方被覆盖，跳过播种",{{"pos",jp(soil)},{"above",name(liveAbove)}});
      if(count(inventory(),"wheat_seeds")<1)throw Failure("missing_item","背包中没有小麦种子");
      J request=p;request["x"]=soil[0];request["y"]=soil[1];request["z"]=soil[2];request.erase("pos");
      J result=api("interact",request);
      if(name(block(above,true))!="wheat")throw Failure("plant_not_applied","右键后未确认耕地上出现小麦",{{"pos",jp(soil)}});
      state["earlyGameSeedPlanted"]=true;state["earlyGameSeedPos"]=jp(soil);save();
      return result;
    }
    return api("interact",p);
  }
  if(job=="breathe")return breathe();
  if(job=="record_death"){setDeath(p.value("death",J::object()));return state;}
  if(job=="chat"){
    const std::string message=p.value("message",std::string());
    const auto first=message.find_first_not_of(" \t\r\n");
    if(message.empty()||message.size()>100||first==std::string::npos)throw Failure("bad_args","聊天文本需为1至100字符且不得为空");
    if(message[first]=='/')throw Failure("bad_args","聊天不能以斜线命令开头");
    auto sent=api("chat",{{"message",message}});progress("chat_sent",{{"characters",message.size()}});return sent.value("result",sent);
  }
  if(job=="bridge_to"&&(p.value("spectatorOperation",std::string())=="bridge"||p.value("guarded",false))){
    const auto live=status(false);
    if(p.contains("spectatorOperation")&&(live.value("username",std::string())!="Alch"||dimension!=p.at("dimension")))
      throw Failure("dimension_mismatch","Alch 与搭路目标不在同一维度");
    return guardedBridge(point(p.at("target")),live,p.value("material",std::string()));
  }
  if(job=="place"&&p.value("spectatorOperation",std::string())=="place"){
    const auto live=status(false);
    if(live.value("username",std::string())!="Alch"||dimension!=p.at("dimension"))
      throw Failure("dimension_mismatch","Alch 与放置目标不在同一维度");
    auto item=p.value("item",std::string());
    if(item.empty())item=filler();
    return api("place",{{"item",item},{"pos",jp(point(p.at("target")))}});
  }
  if(job=="mine_vein"&&p.value("spectatorOperation",std::string())=="dig"){
    const P target=point(p.at("target"));
    auto receipt=api("dig",{{"pos",jp(target)},{"collect",false},{"in_place",true}});
    return {{"mined",1},{"pos",jp(target)},{"receipt",receipt}};
  }
  if(job=="move_to"&&p.value("spectatorOperation",std::string())=="walk"){
    const auto live=status(false);
    if(live.value("username",std::string())!="Alch"||dimension!=p.at("dimension"))
      throw Failure("dimension_mismatch","Alch 与指令目标不在同一维度");
    const P feet=point(live.at("pos"));
    P target=point(p.at("target"));
    if(distance(feet,target)<=9.5){
      target=resolveWalkLanding(target);
      safeStand(target);
      if(feet!=target&&distance(feet,target)<=9.5)rawMove(target,true,feet);
      else if(feet!=target)navigate(target,false);
    }else target=navigate(target,false,true);
    return {{"reached",true},{"pos",jp(target)}};
  }
  // Check live status again at execution. A queued resource plan can outlive
  // the dry landing on which Distribution selected it.
  static const std::set<std::string> resourceJobs={
    "chop_tree","mine_vein","gather_resources","fishbone_mine","collect_drops","explore_cave"
  };
  if(resourceJobs.count(job)){
    const auto live=status(false);
    if((job=="explore_cave"||job=="gather_resources")&&(live.value("in_water",false)||live.value("submerged",false)))survive({{"kind","water_exit"}});
    else if((job=="explore_cave"||job=="gather_resources")&&(live.value("in_lava",false)||live.value("on_fire",false)))survive({{"kind",live.value("in_lava",false)?"lava":"fire"}});
    if(live.value("in_lava",false)||live.value("on_fire",false))throw Failure("survival_priority","危险状态，交给 Tac");
    if(live.value("in_water",false)||live.value("submerged",false)||!live.value("on_ground",true))
      throw Failure("resource_unsafe_position","当前未在安全干燥的落脚点，暂缓采集",{{"pos",live["pos"]}});
    try{requireSafeResourcePosition();}
    catch(const Failure& error){
      if(job=="fishbone_mine"&&error.code=="resource_unsafe_position")
        return {{"stopReason","danger"},{"targetReached",false}};
      throw;
    }
  }
  // A cancelled tree job must get off its own scaffold before ordinary work
  // can navigate elsewhere. Survival and death recovery keep priority.
  if(job!="combat"&&job!="jump_attack"&&job!="survive"&&job!="recover_loot")recoverTreePillar();
  if(job!="combat"&&job!="jump_attack"&&job!="survive"&&job!="recover_loot"&&state.contains("oreScaffold")&&state["oreScaffold"].is_object()&&state["oreScaffold"].value("active",false)){status();recoverOreScaffold();}
  if(job!="combat"&&job!="jump_attack"&&job!="survive"&&job!="recover_loot")recoverTemporaryFacilities();
  if(p.contains("spectatorOperation")){
    const auto live=status();
    if(live.value("username",std::string())!="Alch"||dimension!=p.at("dimension"))throw Failure("dimension_mismatch","Alch 与指令目标不在同一维度");
    const P target=point(p.at("target"));
    const auto op=p.at("spectatorOperation").get<std::string>();
    if(job=="move_to"&&op=="tunnel"){
      navigate(target,true);return {{"reached",true},{"pos",jp(target)}};
    }
    if(job!="mine_vein"||op!="vein")throw Failure("bad_args","未知的旁观指令");
    const auto expected=p.at("block").get<std::string>();
    if(!ends(expected,"_ore"))throw Failure("bad_args","矿脉起点必须是矿石");
    auto family=[](std::string n){return n.rfind("deepslate_",0)==0?n.substr(10):n;};
    auto& journal=state["spectatorVein"];
    const bool resume=journal.is_object()&&journal.value("dimension",std::string())==dimension&&
        journal.value("ore",std::string())==family(expected)&&
        (journal.value("seed",J())==jp(target)||journal.value("pending",std::set<P>{}).count(target));
    if(!resume&&name(block(target,true))!=expected)throw Failure("target_changed","矿脉起点已经变化",{{"pos",jp(target)}});
    std::set<P> pending=resume?journal.at("pending").get<std::set<P>>():std::set<P>{target};
    std::set<P> seen=resume?journal.at("seen").get<std::set<P>>():pending;
    int mined=resume?journal.value("mined",0):0;
    const P seed=resume?point(journal.at("seed")):target;
    auto checkpoint=[&](){
      journal={{"dimension",dimension},{"ore",family(expected)},{"seed",jp(seed)},{"pending",pending},{"seen",seen},{"mined",mined}};
      save();
    };
    checkpoint();
    std::set<P> blocked;
    J failures=J::object();
    P feet=point(live["pos"]);
    std::set<P> inspected;
    auto discover=[&](P q){
      std::vector<P> neighbors;
      for(int x=-1;x<=1;x++)for(int y=-1;y<=1;y++)for(int z=-1;z<=1;z++){
        P n=add(q,{x,y,z});
        // Removing q exposes its six faces. Recheck those even if an
        // earlier cut already inspected the overlapping diagonal shell.
        if(!seen.count(n)&&(!inspected.count(n)||std::abs(x)+std::abs(y)+std::abs(z)==1))
          neighbors.push_back(n);
      }
      observe(neighbors,true);
      for(P n:neighbors){
        const auto type=name(block(n));
        if(type.empty()||type=="void_air")continue;
        inspected.insert(n);
        if(family(type)==family(expected)){pending.insert(n);seen.insert(n);}
      }
    };
    while(!pending.empty()){
      std::optional<P> closest;
      for(P candidate:pending)if(!blocked.count(candidate)&&(!closest||distance(feet,candidate)<distance(feet,*closest)))closest=candidate;
      if(!closest)return {{"warning",true},{"code","vein_incomplete"},{"message","剩余矿块暂不可达，已保存矿脉断点"},{"mined",mined},{"remaining",pending},{"failures",failures}};
      const P q=*closest;
      const auto cell=block(q,true);
      if(name(cell).empty()||name(cell)=="void_air"){blocked.insert(q);failures[jp(q).dump()]="not_loaded";continue;}
      if(family(name(cell))!=family(expected)){
        if(air(cell))discover(q);
        pending.erase(q);checkpoint();continue;
      }
      // q stays in the saved pending set until its neighbors are recorded.
      // On interruption the air-cell branch above resumes discovery at q.
      try{
        if(distance(feet,q)>6)approach(q,false,false,true);
        harvestOre(q);
      }catch(const Failure& e){
        if(!recoverable(e))throw;
        recoverOreScaffold();
        discover(q);
        checkpoint();
        blocked.insert(q);failures[jp(q).dump()]=e.code;
        progress("vein_block_deferred",{{"pos",jp(q)},{"reason",e.code},{"remaining",pending.size()}});
        feet=point(status()["pos"]);continue;
      }
      discover(q);
      ++mined;pending.erase(q);blocked.clear();failures=J::object();checkpoint();
      if(!pending.empty())feet=point(status()["pos"]);
      progress("vein_harvested",{{"pos",jp(q)},{"mined",mined},{"remaining",pending.size()}});
    }
    state.erase("spectatorVein");save();
    return {{"mined",mined},{"pos",jp(target)}};
  }
  if(job=="mine_vein"&&p.value("types",std::vector<std::string>{})==std::vector<std::string>{"ancient_debris"}){
    const auto found=api("findBlocks",{{"types",{"ancient_debris"}},{"radius",64},{"limit",64}});
    const auto inv=inventory();
    const auto wanted=p.value("targetCount",count(inv,"ancient_debris")+1);
    for(const auto& candidate:found.at("blocks")){
      if(count(inventory(),"ancient_debris")>=wanted)break;
      const P ore=point(candidate.at("pos"));
      if(p.contains("target")&&ore!=point(p.at("target")))continue;
      if(protectedAt(ore)||name(block(ore,true))!="ancient_debris")continue;
      const std::string pick=count(inv,"netherite_pickaxe")?"netherite_pickaxe":"diamond_pickaxe";
      equip(pick);
      if(p.value("sealRoute",false)){
        P feet=point(status()["pos"]);
        for(int step=0;step<100&&distance(feet,ore)>1&&distance(add(feet,{0,1,0}),ore)>1;++step){
          int dx=ore[0]-feet[0],dz=ore[2]-feet[2],dy=ore[1]-feet[1];
          int axis=std::abs(dx)>std::abs(dz)?0:2;
          P next=feet;
          int delta=ore[axis]-feet[axis];
          next[axis]+=delta?(delta>0?1:-1):1;
          next[1]+=(dy>0)-(dy<0);
          const P head=add(next,{0,1,0}),floor=add(next,{0,-1,0});
          std::vector<P> space{head,next};
          if(next[1]<feet[1])space.insert(space.begin(),add(head,{0,1,0}));
          if(next[1]>feet[1])space.insert(space.begin(),add(feet,{0,2,0}));
          std::set<P> shell{floor};
          for(P cell:space){
            shell.insert(cell);shell.insert(add(cell,{0,1,0}));
            for(P side:dirs)shell.insert(add(cell,side));
          }
          observe(std::vector<P>(shell.begin(),shell.end()),true);
          const auto material=filler();
          std::set<P> pending;
          for(P cell:shell)if(name(block(cell))=="lava"||(cell==floor&&air(block(cell))))pending.insert(cell);
          while(!pending.empty()){
            const auto remaining=pending.size();
            for(auto it=pending.begin();it!=pending.end();){
              P cell=*it;
              try{api("place",{{"pos",jp(cell)},{"item",material}});}
              catch(const Failure& e){if(e.code!="no_support")throw;++it;continue;}
              if(name(block(cell,true))!=material)throw Failure("lava_unsealed","封堵未生效",{{"pos",jp(cell)}});
              it=pending.erase(it);
            }
            if(pending.size()==remaining)throw Failure("no_support","封堵格周围没有附着面",{{"pos",jp(*pending.begin())}});
          }
          for(P cell:space){
            if(cell==ore||name(block(cell,true))=="ancient_debris")break;
            if(!air(block(cell)))dig(cell,false,false,false);
          }
          if(!stand(next))break;
          feet=rawMove(next,true,feet);
          progress("debris_approach",{{"pos",jp(feet)},{"target",jp(ore)}});
        }
      }
      approachHarvest(ore);
      std::vector<P> faces{add(ore,{0,-1,0}),add(ore,{0,1,0})};
      for(P dir:dirs)faces.push_back(add(ore,dir));
      observe(faces,true);
      for(P face:faces){
        if(name(block(face))!="lava")continue;
        const auto material=filler();
        api("place",{{"item",material},{"pos",jp(face)}});
        if(name(block(face,true))!=material)throw Failure("lava_unsealed","岩浆格未封住",{{"pos",jp(face)}});
      }
      observe(faces,true);
      for(P face:faces)if(liquid(block(face))||name(block(face)).empty())
        throw Failure("unsafe_excavation","矿物相邻格仍有液体或未知",{{"pos",jp(face)}});
      if(falling(block(add(ore,{0,1,0}))))throw Failure("falling_block_risk","矿物上方有松散方块");
      const auto before=count(inventory(),"ancient_debris");
      equip(pick);
      if(name(block(ore,true))!="ancient_debris")continue;
      api("dig",{{"pos",jp(ore)},{"in_place",true},{"collect",true}});
      collectHarvestDrop(ore,"ancient_debris",before);
    }
    const auto total=count(inventory(),"ancient_debris");
    return {{"currentCount",total},{"targetReached",total>=wanted},{"visible",found.at("blocks")}};
  }
  if(job=="explore_cave"||job=="gather_resources"){J q=p;q["mode"]=job=="explore_cave"?"cave":"surface";return explore(q);}
  if(job=="enchant_equipment"||job=="build_enchanting_area"){J q=p;q["mode"]=job=="build_enchanting_area"?"build":"enchant";return enchanting(q);}
  if(job=="chop_tree")return gather(p,true);if(job=="mine_vein")return gather(p,false);if(job=="fishbone_mine")return fishbone(p);if(job=="collect_drops")return collectDrops(p);
  if(job=="move_to"||job=="route_navigate"||job=="navigation_recover"){J q=p;if(!q.contains("target")&&!q.contains("to")){if(q.contains("pos"))q["target"]=q["pos"];else q["target"]=J::array({q.at("x"),q.at("y"),q.at("z")});}if(job=="navigation_recover")q["construct"]=true;return route(q);}
  if(job=="staircase_up"||job=="staircase_down"){
    bool up=job=="staircase_up";int steps=p.value("steps",8);P v=direction(p);
    const bool allowOpen=p.value("allowOpenSpace",up)||hasCaveArmor(inventory());
    std::optional<int> targetY;
    if(p.contains("targetY")){
      if(!p["targetY"].is_number_integer())throw Failure("bad_args","targetY 须为整数");
      targetY=p["targetY"].get<int>();
    }
    const int ironGoal=up?0:std::clamp(p.value("ironTarget",0),0,3);
    const auto material=p.value("material",std::string());
    if(targetY&&!p.contains("steps")&&!ironGoal){
      if(*targetY< -64||*targetY>320)throw Failure("bad_args","targetY 超出主世界高度");
      auto live=status();
      auto remaining=[&](){return (up?1:-1)*(*targetY-point(live.at("pos"))[1]);};
      while(remaining()>0){
        const int before=remaining();
        staircase(up,std::min(64,before),v,material,allowOpen,0,targetY,true);
        live=status();
        if(remaining()>=before)throw Failure("no_progress","阶梯未向目标高度推进",{{"targetY",*targetY},{"pos",live["pos"]}});
      }
      return {{"pos",live["pos"]},{"direct",false}};
    }
    staircase(up,steps,v,material,allowOpen,ironGoal,targetY,true);return {{"pos",status()["pos"]},{"direct",false}};
  }
  if(job=="bridge_to"){bridge(point(p.at("target")),p.value("material",std::string()));return {{"pos",status()["pos"]}};}
  if(job=="place"){std::string item=p.value("item",std::string());if(item.empty()||!p.contains("pos"))throw Failure("bad_args","place 需要 item 和 pos");P target=point(p["pos"]);if(item=="chest"||item=="furnace"||item=="crafting_table")target=placeFacility(item,target);else place(target,item);return {{"placed",item},{"pos",jp(target)}};}
  if(job=="pillar"){pillar(p.value("height",1),p.value("material",std::string()));return {{"pos",status()["pos"]}};}
  if(job=="workshop")return workshop(p);
  if(job=="craft")return craft(p.at("item"),p.value("count",1),p.value("table",J()));
  if(job=="discard_items"){
    auto items=p.value("items",J::array());if(!items.is_array()||items.empty()||items.size()>24)throw Failure("bad_args","discard_items 需要1到24项");J result=J::array(),skipped=J::array();std::map<std::string,int> plan;auto inv=inventory();
    for(const auto& item:items){if(!item.is_object()||!item.contains("item")||!item["item"].is_string()||!item.contains("count")||!item["count"].is_number_integer())throw Failure("bad_args","丢弃条目需明确 item 和整数 count");std::string n=entityItem(item["item"].get<std::string>());int requested=item["count"];if(requested<1||requested>2304)throw Failure("bad_args","丢弃数量须为1到2304");if(std::find(RUBBLE.begin(),RUBBLE.end(),n)==RUBBLE.end()){skipped.push_back({{"item",n},{"code","protected_item"}});continue;}plan[n]+=requested;}
    if(plan.empty())throw Failure("protected_item","清槽仅允许普通石料泥沙，未执行任何丢弃",{{"skipped",skipped}});
    for(auto& entry:plan)if(entry.second>count(inv,entry.first)){if(p.value("strict",false))throw Failure("missing_item","整批丢弃预检发现数量不足，未执行任何丢弃",{{"item",entry.first},{"requested",entry.second},{"available",count(inv,entry.first)}});skipped.push_back({{"item",entry.first},{"code","count_clamped"},{"requested",entry.second},{"available",count(inv,entry.first)}});entry.second=count(inv,entry.first);}
    if(!skipped.empty())progress("discard_skipped_protected",{{"skipped",skipped},{"message","已跳过受保护物品，继续清理普通石料"}});
    result=discardAtPit(plan,false);return {{"items",result},{"skipped",skipped},{"emptySlots",inventory().value("empty_slots",-1)}};
  }
  if(job=="mark_anchor")return anchor(p);if(job=="combat"||job=="jump_attack")return combat(p);if(job=="survive")return survive(p);if(job=="maintain")return maintain(p);if(job=="recover_loot")return recover(p);
  if(job=="equip"){
    std::string slot=p.value("slot",std::string("hand"));
    static const std::map<std::string,std::string> aliases={{"chest","torso"},{"chestplate","torso"},{"helmet","head"},{"leggings","legs"},{"boots","feet"},{"offhand","off-hand"},{"mainhand","hand"}};
    if(aliases.count(slot))slot=aliases.at(slot);
    equip(p.at("item"),slot);return {{"equipped",p.at("item")},{"slot",slot}};
  }
  if(job=="workflow"){auto jobs=p.at("jobs");if(!jobs.is_array()||jobs.empty()||jobs.size()>24)throw Failure("bad_args","工作流需1到24项任务");J results=J::array();for(auto task:jobs){if(task.value("type",std::string())=="workflow")throw Failure("bad_args","工作流不可递归");results.push_back(run(task.at("type"),task.value("params",J::object())));}return results;}
  throw Failure("unknown_script","没有该 C++ 自动化脚本："+job);
}
}
