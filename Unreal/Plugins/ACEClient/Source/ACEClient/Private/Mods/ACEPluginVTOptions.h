#pragma once
#include "CoreMinimal.h"
#include "Dom/JsonObject.h"

namespace ACEPluginVTOptions
{
    enum class EType { Bool, Number, Optional, Text, Combat, BuffMargin };
    struct FOption
    {
        const TCHAR* Name;
        const TCHAR* Key;
        EType Type;
        double Default;
        double Scale;
    };
    // Profile distances are metres. Retail settings express them in map units.
    inline constexpr FOption Options[]={
        {TEXT("enablecombat"),TEXT("combat"),EType::Combat,0,1},
        {TEXT("enablenav"),TEXT("navigation"),EType::Bool,false,1},
        {TEXT("useprojectileawareness"),TEXT("projectile_awareness"),EType::Bool,true,1},
        {TEXT("collisionprojectileradius"),TEXT("projectile_radius"),EType::Number,.4,1},
        {TEXT("collisionstepdistance"),TEXT("projectile_step"),EType::Number,.7,1},
        {TEXT("maximumcollisioncheckspertick"),TEXT("projectile_checks"),EType::Number,500,1},
        {TEXT("enablebuffing"),TEXT("buffing"),EType::Bool,true,1},
        {TEXT("enablelooting"),TEXT("looting"),EType::Bool,false,1},
        {TEXT("ringdistance"),TEXT("ring_range"),EType::Number,5,240},
        {TEXT("dooropenrange"),TEXT("door_range"),EType::Number,2,240},
        {TEXT("dooridrange"),TEXT("door_id_range"),EType::Number,20,240},
        {TEXT("minimumringtargets"),TEXT("ring_min_targets"),EType::Number,4,1},
        {TEXT("spelldiffexcessthreshold-hunt"),TEXT("skill_margin"),EType::Number,30,1},
        {TEXT("spelldiffexcessthreshold-buff"),TEXT("buff_skill_margin"),EType::BuffMargin,30,1},
        {TEXT("attackdistance"),TEXT("radius"),EType::Number,30,240},
        {TEXT("approachdistance"),TEXT("approach_range"),EType::Number,60,240},
        {TEXT("navclosestoprange"),TEXT("waypoint_radius"),EType::Number,.8,240},
        {TEXT("navfarstoprange"),TEXT("waypoint_far_radius"),EType::Number,239999760,240},
        {TEXT("rebufftimeremainingseconds"),TEXT("refresh_seconds"),EType::Number,300,1},
        {TEXT("defaultmeleeattackheight"),TEXT("height"),EType::Number,2,1},
        {TEXT("recharge-norm-mana"),TEXT("mana_threshold"),EType::Number,45,1},
        {TEXT("recharge-norm-hitp"),TEXT("health_threshold"),EType::Number,65,1},
        {TEXT("recharge-norm-stam"),TEXT("stamina_threshold"),EType::Number,50,1},
        {TEXT("recharge-helper-hitp"),TEXT("helper_health_threshold"),EType::Number,0,1},
        {TEXT("recharge-helper-stam"),TEXT("helper_stamina_threshold"),EType::Number,0,1},
        {TEXT("recharge-helper-mana"),TEXT("helper_mana_threshold"),EType::Number,0,1},
        {TEXT("helperdistancehitp"),TEXT("helper_health_range"),EType::Number,74.5,240},
        {TEXT("helperdistancestam"),TEXT("helper_stamina_range"),EType::Number,74.5,240},
        {TEXT("helperdistancemana"),TEXT("helper_mana_range"),EType::Number,40,240},
        {TEXT("minimumhealkitsuccesschance"),TEXT("kit_min_success"),EType::Number,0,1},
        {TEXT("idlebufftopofftimeseconds"),TEXT("idle_buff_seconds"),EType::Number,1200,1},
        {TEXT("refillwornmana-item-manapercent"),TEXT("item_mana_threshold"),EType::Number,20,1},
        {TEXT("recharge-notarg-hitp"),TEXT("idle_health_threshold"),EType::Number,0,1},
        {TEXT("recharge-notarg-stam"),TEXT("idle_stamina_threshold"),EType::Number,0,1},
        {TEXT("recharge-notarg-mana"),TEXT("idle_mana_threshold"),EType::Number,0,1},
        {TEXT("corpseapproachrange-max"),TEXT("loot_range"),EType::Number,15,240},
        {TEXT("idlecraftcount_healthkits"),TEXT("craft_health_kits"),EType::Number,0,1},
        {TEXT("idlecraftcount_healthfood"),TEXT("craft_health_food"),EType::Number,0,1},
        {TEXT("idlecraftcount_stamkits"),TEXT("craft_stamina_kits"),EType::Number,0,1},
        {TEXT("idlecraftcount_stamfood"),TEXT("craft_stamina_food"),EType::Number,0,1},
        {TEXT("idlecraftcount_manakits"),TEXT("craft_mana_kits"),EType::Number,0,1},
        {TEXT("idlecraftcount_manafood"),TEXT("craft_mana_food"),EType::Number,0,1},
        {TEXT("spellcompmin-critical"),TEXT("component_critical"),EType::Number,4,1},
        {TEXT("spellcompmin-normal"),TEXT("component_normal"),EType::Number,20,1},
        {TEXT("spellcompmin-idle"),TEXT("component_idle"),EType::Number,20,1},
        {TEXT("autocraftitems"),TEXT("auto_craft"),EType::Bool,false,1},
        {TEXT("autofellowmanagement"),TEXT("auto_fellowship"),EType::Bool,false,1},
        {TEXT("usekitsinmagicmode"),TEXT("kits_in_magic"),EType::Bool,true,1},
        {TEXT("gotopeacemodetousekits"),TEXT("kit_peace"),EType::Bool,false,1},
        {TEXT("idlebufftopoff"),TEXT("idle_buff_topoff"),EType::Bool,false,1},
        {TEXT("autoattackpower"),TEXT("auto_attack_power"),EType::Bool,false,1},
        {TEXT("userecklessness"),TEXT("use_recklessness"),EType::Bool,false,1},
        {TEXT("lootfellowcorpses"),TEXT("loot_fellow_corpses"),EType::Bool,false,1},
        {TEXT("lootallcorpses"),TEXT("loot_all_corpses"),EType::Bool,false,1},
        {TEXT("refillwornmana"),TEXT("item_mana"),EType::Bool,true,1},
        {TEXT("readunknownscrolls"),TEXT("read_unknown_scrolls"),EType::Bool,false,1},
        {TEXT("autostack"),TEXT("autostack"),EType::Bool,false,1},
        {TEXT("enablemeta"),TEXT("meta_enabled"),EType::Bool,true,1},
        {TEXT("idlepeacemode"),TEXT("idle_peace"),EType::Bool,false,1},
        {TEXT("peacemodewhenidle"),TEXT("idle_peace"),EType::Bool,false,1},
        {TEXT("opendoors"),TEXT("open_doors"),EType::Bool,false,1},
        {TEXT("stopmacrondeath"),TEXT("stop_on_death"),EType::Bool,false,1},
        {TEXT("stopmacroondeath"),TEXT("stop_on_death"),EType::Bool,false,1},
        {TEXT("autocram"),TEXT("autocram"),EType::Bool,false,1},
        {TEXT("navpriorityboost"),TEXT("nav_priority"),EType::Bool,false,1},
        {TEXT("lootpriorityboost"),TEXT("loot_priority"),EType::Bool,false,1},
        {TEXT("boostlootpriority"),TEXT("loot_priority"),EType::Bool,false,1},
        {TEXT("lootonlyrarecorpses"),TEXT("loot_only_rare"),EType::Bool,false,1},
        {TEXT("autosalvage"),TEXT("salvage_combine"),EType::Bool,false,1},
        {TEXT("combinesalvage"),TEXT("salvage_combine"),EType::Bool,false,1},
        {TEXT("followaroundcorners"),TEXT("follow_corners"),EType::Bool,false,1},
        {TEXT("dohelp"),TEXT("do_help"),EType::Bool,true,1},
        {TEXT("summonpets"),TEXT("summon_pets"),EType::Bool,false,1},
        {TEXT("petrangemode"),TEXT("pet_range_mode"),EType::Number,0,1},
        {TEXT("petcustomrange"),TEXT("pet_range"),EType::Number,5,240},
        {TEXT("petmonsterdensity"),TEXT("pet_min_targets"),EType::Number,1,1},
        {TEXT("fastcastbuffs"),TEXT("fast_cast_buffs"),EType::Bool,true,1},
        {TEXT("splitpeas"),TEXT("split_peas"),EType::Bool,true,1},
        {TEXT("allowdebufffallback"),TEXT("debuff_fallback"),EType::Bool,false,1},
        {TEXT("debuffprecastseconds"),TEXT("debuff_refresh"),EType::Number,5,1},
        {TEXT("targetlock"),TEXT("target_lock"),EType::Bool,true,1},
        {TEXT("randomhelperbuffs"),TEXT("random_helper_buffs"),EType::Bool,false,1},
        {TEXT("dojiggle"),TEXT("cast_jiggle"),EType::Bool,false,1},
        {TEXT("jumpoutwandcasting"),TEXT("jump_out_wand"),EType::Bool,false,1},
        {TEXT("randomhelperintervalseconds"),TEXT("random_helper_interval"),EType::Number,5,1},
        {TEXT("buffprofile_prots"),TEXT("protection_profile"),EType::Number,2,1},
        {TEXT("buffprofile_banes"),TEXT("bane_profile"),EType::Number,2,1},
        {TEXT("targetselectmethod"),TEXT("target_select"),EType::Number,1,1},
        {TEXT("targetselectanglerange"),TEXT("target_angle_range"),EType::Number,5,240},
        {TEXT("attackminimumdistance"),TEXT("minimum_range"),EType::Number,0,240},
        {TEXT("blacklistmonsterattemptcount"),TEXT("monster_attempts"),EType::Number,4,1},
        {TEXT("blacklistmonstertimeoutseconds"),TEXT("monster_blacklist_seconds"),EType::Number,120,1},
        {TEXT("corpselootitemmaxattempts"),TEXT("corpse_loot_item_max_attempts"),EType::Number,20,1},
        {TEXT("blacklistcorpseopenattemptcount"),TEXT("corpse_attempts"),EType::Number,30,1},
        {TEXT("blacklistcorpseopentimeoutseconds"),TEXT("corpse_blacklist_seconds"),EType::Number,200,1},
        {TEXT("arcrange"),TEXT("arc_range"),EType::Number,5,240},
        {TEXT("usearcs"),TEXT("use_arcs"),EType::Number,1,1},
        {TEXT("debuffeachfirst"),TEXT("debuff_each_first"),EType::Number,1,1},
        {TEXT("manastonelootcount"),TEXT("mana_stone_loot_count"),EType::Number,0,1},
        {TEXT("manatankminimummana"),TEXT("mana_tank_minimum"),EType::Number,1000,1},
        {TEXT("staminatohealthmultiplier"),TEXT("stamina_health_multiplier"),EType::Number,1,1},
        {TEXT("manatohealthmultiplier"),TEXT("mana_health_multiplier"),EType::Number,1,1},
        {TEXT("ghostmonsterspellattemptcount"),TEXT("ghost_spell_attempts"),EType::Number,20,1},
        {TEXT("ghostdeletehptrackerseconds"),TEXT("ghost_hp_seconds"),EType::Number,600,1},
        {TEXT("switchwandstodebuff"),TEXT("switch_debuff_wand"),EType::Bool,true,1},
        {TEXT("castdispelself"),TEXT("dispel_self"),EType::Bool,false,1},
        {TEXT("usedispelitems"),TEXT("dispel_items"),EType::Bool,false,1},
        {TEXT("debuffselectionmethod"),TEXT("debuff_selection"),EType::Number,2,1},
        {TEXT("manachargeswhenoff"),TEXT("mana_charges_when_off"),EType::Bool,false,1},
        {TEXT("deleteghostmonsters"),TEXT("delete_ghost_monsters"),EType::Bool,false,1},
        {TEXT("deleteghostmonstersbyhptracker"),TEXT("delete_ghost_hp"),EType::Bool,false,1},
        {TEXT("doorlockpickdiffexcessthreshold"),TEXT("door_lockpick_margin"),EType::Number,0,1},
        {TEXT("buffwithuntrained-life"),TEXT("untrained_life_buff_max_character_level"),EType::Optional,0,1},
        {TEXT("buffwithuntrained-item"),TEXT("untrained_item_buff_max_character_level"),EType::Optional,0,1},
        {TEXT("buffwithuntrained-creature"),TEXT("untrained_creature_buff_max_character_level"),EType::Optional,0,1},
        {TEXT("buffprofile-prots"),TEXT("protection_custom"),EType::Text,0,1},
        {TEXT("buffprofile-banes"),TEXT("bane_custom"),EType::Text,0,1},
    };

    template<typename Lookup>
    TSharedPtr<FJsonValue> Read(const FOption& Option,Lookup Get)
    {
        auto Value=Get(Option.Key);
        switch(Option.Type)
        {
        case EType::Text:
            return MakeShared<FJsonValueString>(Value && Value->Type==EJson::String ? Value->AsString() : TEXT("ALL"));
        case EType::Combat:
            return MakeShared<FJsonValueBoolean>(Value && Value->Type==EJson::String && Value->AsString()!=TEXT("off"));
        case EType::Bool:
        {
            bool On=Option.Default!=0;
            if(Value)Value->TryGetBool(On);
            return MakeShared<FJsonValueBoolean>(On);
        }
        default:
        {
            double Number=Option.Default;
            if(Option.Type==EType::BuffMargin && !Value)Value=Get(TEXT("skill_margin"));
            if((!Value || !Value->TryGetNumber(Number)) && Option.Type==EType::Optional)return nullptr;
            return MakeShared<FJsonValueNumber>(Number/Option.Scale);
        }
        }
    }
}
