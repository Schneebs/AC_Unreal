using System;
using System.Collections;
using System.Collections.Concurrent;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Text;
using System.Threading;
using System.Web.Script.Serialization;

// Exercise two original plugins in separate helpers, using the same records as
// the game's client-local broker. No game account, network or retail files change.
class SharedDriver
{
    static readonly JavaScriptSerializer Json=new JavaScriptSerializer {MaxJsonLength=8*1024*1024};
    static readonly List<Peer> Peers=new List<Peer>();
    static readonly Dictionary<string,Dictionary<string,object>> States=new Dictionary<string,Dictionary<string,object>>();
    static long nextViews;
    static readonly Dictionary<string,string> ArtReplies=new Dictionary<string,string>();
    static string PortalDat;
    static bool backlogNextMagQuery;
    static bool rejectNextRemoteClick;
    static string backlogRequest;
    static string Encode(string s){return Convert.ToBase64String(Encoding.UTF8.GetBytes(s));}
    static string Decode(string s){return Encoding.UTF8.GetString(Convert.FromBase64String(s));}
    sealed class Peer : IDisposable
    {
        internal readonly Process Process;
        internal readonly string Role;
        internal readonly ConcurrentQueue<string> Lines=new ConcurrentQueue<string>();
        internal readonly Dictionary<int,Dictionary<string,object>> Views=new Dictionary<int,Dictionary<string,object>>();
        internal readonly Dictionary<int,string> Parts=new Dictionary<int,string>();
        internal readonly List<string> Log=new List<string>();
        internal readonly HashSet<string> Bars=new HashSet<string>();
        internal readonly HashSet<string> Wants=new HashSet<string>();
        internal bool Ready;
        internal Peer(string driver,string host,string dll,string role,string entry)
        {
            Role=role;
            var info=new ProcessStartInfo(driver,"\""+host+"\" \""+dll+"\" test"+(entry==null?"":" "+entry))
                {UseShellExecute=false,CreateNoWindow=true,RedirectStandardInput=true,RedirectStandardOutput=true,RedirectStandardError=true};
            info.EnvironmentVariables["AC_TEST_SHARED_REPLIES"]="1";
            Process=Process.Start(info);
            Process.OutputDataReceived+=(s,e)=>{if(e.Data!=null)Lines.Enqueue(e.Data);};
            Process.ErrorDataReceived+=(s,e)=>{if(e.Data!=null)Lines.Enqueue("STDERR "+e.Data);};
            Process.BeginOutputReadLine();Process.BeginErrorReadLine();Peers.Add(this);
        }
        internal void Send(string line){Process.StandardInput.WriteLine(line);Process.StandardInput.Flush();}
        public void Dispose()
        {
            try{Process.StandardInput.Close();if(!Process.WaitForExit(3000))Process.Kill();}catch{}
            File.WriteAllLines(Path.Combine(Path.GetDirectoryName(Process.StartInfo.FileName),Role+".log"),Log);
            Process.Dispose();
        }
    }
    static void Pump()
    {
        long now=Stopwatch.GetTimestamp();
        if(now>=nextViews){nextViews=now+Stopwatch.Frequency/10;foreach(var p in Peers.Where(p=>p.Ready))Refresh(p);}
        foreach(var peer in Peers)
        {
            string line;
            while(peer.Lines.TryDequeue(out line))
            {
                peer.Log.Add(line);
                string[] f=line.Split('\t');
                if(f[0]=="READY")peer.Ready=true;
                if(f[0]=="GETHUDART"&&ArtReplies.ContainsKey(f[1]))peer.Send(ArtReplies[f[1]]);
                if(f[0]=="BAR")peer.Bars.Add(Decode(f[2]));
                if(f[0]=="VIEWPART"){int id=int.Parse(f[1]);peer.Parts[id]=(peer.Parts.ContainsKey(id)?peer.Parts[id]:"")+f[2];}
                if(f[0]=="VIEWSHOW")
                {int id=int.Parse(f[1]);var v=Json.Deserialize<Dictionary<string,object>>(Decode(peer.Parts[id]));v["id"]=id;if(!v.ContainsKey("skin")&&peer.Views.ContainsKey(id)&&peer.Views[id].ContainsKey("skin"))v["skin"]=peer.Views[id]["skin"];peer.Views[id]=v;peer.Parts.Remove(id);}
                if(f[0]=="VIEWHIDE")peer.Views.Remove(int.Parse(f[1]));
                if(f[0]=="SHAREDWANT"&&f.Length==2&&peer.Ready)
                {
                    peer.Wants.Add(f[1]);
                    var source=Peers.FirstOrDefault(p=>p.Role==f[1]);
                    if(source!=null&&States.ContainsKey(f[1]))
                        peer.Send("SHAREDSTATE\t"+f[1]+"\t"+source.Process.Id+"\t"+Encode(Json.Serialize(States[f[1]])));
                }
                if(f[0]=="SHAREDSTATE"&&f.Length==3)
                {
                    States[f[1]]=Json.Deserialize<Dictionary<string,object>>(Decode(f[2]));
                    foreach(var consumer in Peers.Where(p=>p.Wants.Contains(f[1])))consumer.Send("SHAREDSTATE\t"+f[1]+"\t"+peer.Process.Id+"\t"+f[2]);
                }
                if(f[0]=="SHAREDCALL"&&f.Length==4)
                {
                    if(rejectNextRemoteClick && peer.Role=="VirindiHUDs")
                    {
                        rejectNextRemoteClick=false;
                        peer.Send("SHAREDERROR\t"+Encode("Test: remote input queue full"));
                        Refresh(peer);
                        continue;
                    }
                    var target=Peers.Single(p=>p.Process.Id.ToString()==f[1]);
                    target.Send("SHAREDCALL\t"+f[2]+"\t"+f[3]);
                }
                if(f[0]=="SHAREDQUERY"&&f.Length==5)
                {
                    if(peer.Role=="MagTools" && backlogNextMagQuery)
                    {
                        backlogNextMagQuery=false;
                        backlogRequest=f[3];
                        for(int i=0;i<768;i++)peer.Send("MAGTEST\tordered\t"+i);
                    }
                    Peers.Single(p=>p.Process.Id.ToString()==f[1]).Send("SHAREDQUERY\t"+peer.Process.Id+"\t0\t"+f[3]+"\t"+f[4]);
                }
                if(f[0]=="SHAREDRESULT"&&f.Length==5)
                {
                    if(f[3]==backlogRequest)
                    {
                        var result=Json.Deserialize<Dictionary<string,object>>(Decode(f[4]));
                        if(!result.ContainsKey("needs")||result.ContainsKey("action"))throw new Exception("Asking if an item needs appraisal also classified it");
                    }
                    Peers.Single(p=>p.Process.Id.ToString()==f[1]).Send("SHAREDRESULT\t"+peer.Process.Id+"\t"+f[3]+"\t"+f[4]);
                }
                if(f[0]=="TEXT")Console.WriteLine(peer.Role+": "+Decode(f[1]));
            }
        }
    }
    static void Wait(Func<bool> condition,string why,int timeout=4000)
    {
        var clock=Stopwatch.StartNew();
        do{Pump();if(condition())return;Thread.Sleep(10);}while(clock.ElapsedMilliseconds<timeout);
        throw new Exception("Timed out: "+why);
    }
    static Dictionary<string,object> View(Peer peer,string title){return peer.Views.Values.FirstOrDefault(v=>(string)v["title"]==title);}
    static Dictionary<string,object>[] Controls(Dictionary<string,object> view)
    {return view==null?new Dictionary<string,object>[0]:((IEnumerable)view["controls"]).Cast<Dictionary<string,object>>().ToArray();}
    static bool Setting(string key){return States.ContainsKey("uTank2")&&States["uTank2"].ContainsKey("settings")&&(bool)((Dictionary<string,object>)States["uTank2"]["settings"])[key];}
    static void CheckOracle(Peer oracle,bool online)
    {
        if(oracle==null)return;
        var start=oracle.Log.Count;
        string expected="VTank: not loaded";
        if(online)
        {
            Func<bool,string> flag=value=>value?"ON":"off";
            expected="VTank: macro "+flag((bool)States["uTank2"]["macro"])+"   combat "+flag(Setting("EnableCombat"))+
                "   loot "+flag(Setting("EnableLooting"))+"   nav "+flag(Setting("EnableNav"))+"   meta "+flag(Setting("EnableMeta"));
        }
        oracle.Send("COMMAND\t"+Encode("/od vtank"));
        Wait(()=>oracle.Log.Skip(start).Any(l=>l.StartsWith("TEXT\t") && Decode(l.Substring(5)).Contains(expected)),"Oracle sees "+expected);
    }
    const string MainWindow="Virindi Tank v.1.0.0.0", RemoteWindow="VT MiniRemote";
    static bool Shows(Peer peer,string title,string caption,bool value)
    {
        return Controls(View(peer,title)).Any(c=>(string)c["kind"]=="check"&&(string)c["text"]==caption&&(bool)c["on"]==value);
    }
    static void VerifyCheckbox(Peer tank,Peer hud,string setting,string mainCaption,string remoteCaption)
    {
        Func<bool> read=()=>setting==null?(bool)States["uTank2"]["macro"]:Setting(setting);
        bool initial=read();
        Action<bool> waitForBoth=value=>Wait(()=>read()==value&&Shows(tank,MainWindow,mainCaption,value)&&Shows(hud,RemoteWindow,remoteCaption,value),
            "both windows show "+mainCaption+"="+value);
        waitForBoth(initial);
        var view=View(tank,MainWindow);
        var control=Controls(view).Single(c=>(string)c["text"]==mainCaption&&(string)c["kind"]=="check");
        tank.Send("INPUT\t"+view["id"]+"\t"+control["id"]+"\tclick");
        waitForBoth(!initial);
        if(setting=="EnableCombat")SaveRemoteFrame(hud,!initial);
        Click(hud,remoteCaption);
        waitForBoth(initial);
        if(setting=="EnableCombat")SaveRemoteFrame(hud,initial);
        Console.WriteLine("Verified both windows and the live setting: "+mainCaption);
    }
    static void SaveRemoteFrame(Peer hud,bool combat)
    {
        string path=Path.Combine(Path.GetDirectoryName(hud.Process.StartInfo.FileName),"MiniRemote-combat-"+(combat?"on":"off")+".json");
        File.WriteAllText(path,Json.Serialize(View(hud,RemoteWindow)));
    }
    static void Click(Peer hud,string text)
    {
        var view=View(hud,"VT MiniRemote");var control=Controls(view).Single(c=>(string)c["text"]==text);
        hud.Send("INPUT\t"+view["id"]+"\t"+control["id"]+"\tclick");
    }
    static void Refresh(Peer peer){peer.Send("VIEWS");}
    static void ClickAt(Peer hud,int x,int y)
    {
        var v=View(hud,"VT MiniRemote");var c=Controls(v).Single(r=>Convert.ToInt32(r["x"])==x&&Convert.ToInt32(r["y"])==y);
        hud.Send("INPUT\t"+v["id"]+"\t"+c["id"]+"\tclick");
    }
    static void Initialize(Peer peer,string tables,bool registered,string beforeEnter=null)
    {
        if(registered)peer.Send("ENDREG");
        // DATPATH must precede table loading, as it does in the native broker.
        if(!String.IsNullOrEmpty(PortalDat))peer.Send("DATPATH\t"+Encode(PortalDat));
        foreach(string line in File.ReadLines(tables))peer.Send(line);
        if(!String.IsNullOrEmpty(PortalDat))peer.Send("DATPATH\t"+Encode(PortalDat));
        peer.Send("BEGIN\t43\tQWxpY2U=\tVGVzdA==");
        peer.Send("STATE\t2095644713\t31\t90\t12\t45\t0\t1\t200\t500\t500\t400\t400\t350\t350\t500\t400\t350\t250\t250\t250\t250\t250\t250\t200\t200\t200\t200\t200\t200");
        peer.Send("OBJECT\t43\tQWxpY2U=\t24\t0\t0\t-21.5\t-1.8\t31\t90\t12\t218103808\t1");
        if(beforeEnter!=null)peer.Send(beforeEnter);
        peer.Send("ENTER");peer.Send("TICK");
    }
    static int Main(string[] args)
    {
        try
        {
            PortalDat=args.Length>6?args[6]:null;
            string artFile=Path.Combine(Path.GetDirectoryName(args[4]),"HUDs-art.txt");
            if(File.Exists(artFile))foreach(var line in File.ReadLines(artFile)){var f=line.Split('\t');if(f.Length==5)ArtReplies[f[1]]=line;}
            var hud=new Peer(args[0],args[1],args[3],"VirindiHUDs","VirindiHUDs.PluginCore");
            Initialize(hud,args[4],true);
            Wait(()=>hud.Ready,"HUDs startup");
            hud.Send("OPEN\t-2147483647");Refresh(hud);
            Wait(()=>View(hud,"VT MiniRemote")!=null,"MiniRemote launched from bar before vTank");
            if(!hud.Bars.Contains("VT MiniRemote"))throw new Exception("MiniRemote missing from plugin bar");
            Click(hud,"On");
            Wait(()=>hud.Log.Any(s=>s.StartsWith("TEXT\t")&&Decode(s.Substring(5)).Contains("Start Virindi Tank")),"offline remote feedback");
            Refresh(hud);
            Wait(()=>Shows(hud,RemoteWindow,"On",false),"offline click restores the stopped macro indicator");
            Peer oracle=null;
            if(args.Length>9&&!String.IsNullOrEmpty(args[9]))
            {
                oracle=new Peer(args[0],args[1],args[9],"OracleOfDereth","OracleOfDereth.PluginCore");
                Initialize(oracle,args[4],true);
                Wait(()=>oracle.Bars.Contains("Oracle Of Dereth")&&oracle.Wants.SetEquals(new[]{"uTank2"})&&
                    oracle.Log.Contains("COMMANDWANT\tod"),"Oracle bar, command and subscription");
                if(oracle.Log.Contains("COMMANDWANT\tmyquests"))throw new Exception("Oracle stole a monitored server command");
                oracle.Send("OPEN\t1");Refresh(oracle);
                Wait(()=>oracle.Views.Count>0,"Oracle opens from toolbar");
                CheckOracle(oracle,false);
                oracle.Send("GROUP\t43\t1\t"+Encode("Example")+"\t1\t1\t0");
                oracle.Send("FELLOW\t43\t30\t100\t90\t80\t12\t13\t14\t1\tQWxpY2U=\t1");
                oracle.Send("FELLOW\t44\t30\t100\t90\t80\t12\t13\t14\t1\tQm9i\t1");
                oracle.Send("CHECKFELLOWS");
                Wait(()=>oracle.Log.Contains("FELLOWS verified"),"Oracle reads the party and landcell without client pointers");
            }
            var tank=new Peer(args[0],args[1],args[2],"uTank2",null);
            Initialize(tank,args[4],false);
            Wait(()=>States.ContainsKey("uTank2")&&States["uTank2"].ContainsKey("settings"),"live vTank service");
            if(args.Length>8&&!String.IsNullOrEmpty(args[8]))
            {
                var target=new Peer(args[0],args[1],args[8],"TargetHUD","TargetHUD.PluginCore");
                Initialize(target,args[4],true,"SHAREDSTATE\tuTank2\t"+tank.Process.Id+"\t"+Encode(Json.Serialize(States["uTank2"])));
                string monster="OBJECT\t78\t"+Encode("Mudlurk Mosswart")+"\t5\t0\t0\t-21.5\t-1.8\t31\t90\t12\t218103808\t1";
                tank.Send(monster);target.Send(monster);
                target.Send("CHECKTARGETELEMENT");
                Wait(()=>target.Log.Any(s=>s.StartsWith("TargetHUD element ")),"original TargetHUD queries original vTank");
            }
            Refresh(hud);Thread.Sleep(100);Pump();
            bool combatBefore=Setting("EnableCombat");
            rejectNextRemoteClick=true;
            Click(hud,"Combat");
            Wait(()=>hud.Log.Any(s=>s.StartsWith("TEXT\t")&&Decode(s.Substring(5))=="Test: remote input queue full"),"busy remote feedback");
            Wait(()=>Shows(hud,RemoteWindow,"Combat",combatBefore)&&Setting("EnableCombat")==combatBefore,"rejected click restores the confirmed combat setting");
            foreach(var pair in new[]{new[]{"Buff","EnableBuffing"},new[]{"Combat","EnableCombat"},new[]{"Navigate","EnableNav"},new[]{"Loot","EnableLooting"},new[]{"Meta","EnableMeta"},new[]{"C","FollowAroundCorners"}})
            {
                var otherSettings=((Dictionary<string,object>)States["uTank2"]["settings"])
                    .Where(option=>option.Key!=pair[1]).ToDictionary(option=>option.Key,option=>(bool)option.Value);
                bool macro=(bool)States["uTank2"]["macro"];
                bool before=Setting(pair[1]);Click(hud,pair[0]);
                Wait(()=>Setting(pair[1])!=before,"original MiniRemote changes "+pair[1]);
                if(otherSettings.Any(option=>Setting(option.Key)!=option.Value)||(bool)States["uTank2"]["macro"]!=macro)
                    throw new Exception(pair[0]+" changed another setting or the master switch");
                Refresh(hud);
                Wait(()=>Controls(View(hud,"VT MiniRemote")).Any(c=>(string)c["text"]==pair[0]&&(bool)c["on"]==!before),"MiniRemote receives "+pair[1]);
                Click(hud,pair[0]);Wait(()=>Setting(pair[1])==before,"restore "+pair[1]);Refresh(hud);
                Console.WriteLine("Verified original remote -> real vTank -> remote: "+pair[1]);
            }
            Click(hud,"On");Wait(()=>(bool)States["uTank2"]["macro"],"MiniRemote starts real macro");
            CheckOracle(oracle,true);
            Refresh(hud);Wait(()=>Controls(View(hud,"VT MiniRemote")).Any(c=>(string)c["text"]=="On"&&(bool)c["on"]),"macro indicator");
            Click(hud,"On");Wait(()=>!(bool)States["uTank2"]["macro"],"MiniRemote stops real macro");
            Click(hud,"F");Wait(()=>tank.Log.Any(s=>s.StartsWith("TEXT\t")&&Decode(s.Substring(5)).Contains("Force buff enabled")),"Force Buff");
            Click(hud,"CF");Wait(()=>tank.Log.Any(s=>s.StartsWith("TEXT\t")&&Decode(s.Substring(5)).Contains("Force buff canceled")),"Cancel Force Buff");
            bool locked=Setting("TargetLock");ClickAt(hud,46,0);Wait(()=>Setting("TargetLock")!=locked,"target lock");
            ClickAt(hud,62,0);Refresh(tank);Wait(()=>View(tank,"Virindi Tank v.1.0.0.0")!=null,"MiniRemote opens original main vTank view");
            VerifyCheckbox(tank,hud,"EnableBuffing","Enable Buffing","Buff");
            VerifyCheckbox(tank,hud,"EnableCombat","Enable Combat","Combat");
            var main=View(tank,MainWindow);
            var combat=Controls(main).Single(c=>(string)c["name"]=="cEnableCombat");
            string clickCombat="INPUT\t"+main["id"]+"\t"+combat["id"]+"\tclick";
            int published=tank.Log.Count(s=>s.StartsWith("SHAREDSTATE\tuTank2\t"));
            tank.Send(clickCombat+Environment.NewLine+clickCombat);
            Wait(()=>tank.Log.Count(s=>s.StartsWith("SHAREDSTATE\tuTank2\t"))>=published+2,"two consecutive main-window changes reach the shared service");
            VerifyCheckbox(tank,hud,"EnableNav","Enable Navigation","Navigate");
            VerifyCheckbox(tank,hud,"EnableLooting","Enable Looting","Loot");
            VerifyCheckbox(tank,hud,"EnableMeta","Enable Meta","Meta");
            VerifyCheckbox(tank,hud,null,"Run Macro","On");
            hud.Send("OBJECT\t44\tQm9i\t24\t0\t0\t-21.5\t-1.8\t35\t90\t12\t218103808\t1");
            hud.Send("STATE\t2095644713\t31\t90\t12\t45\t44\t1\t200\t500\t500\t400\t400\t350\t350\t500\t400\t350\t250\t250\t250\t250\t250\t250\t200\t200\t200\t200\t200\t200");
            int callStart=hud.Log.Count;Click(hud,"FC");
            Wait(()=>Setting("EnableNav")&&!Setting("EnableLooting")&&!Setting("EnableCombat")&&(bool)States["uTank2"]["macro"],"follow selected character");
            if(!hud.Log.Skip(callStart).Any(s=>s.StartsWith("SHAREDCALL\t")&&Decode(s.Split('\t')[3]).Contains("NavSetFollowTarget")))throw new Exception("FC lost follow target");
            Click(hud,"On");Wait(()=>!(bool)States["uTank2"]["macro"],"stop following");
            // Change vTank directly; MiniRemote must observe external changes too.
            tank.Send("COMMAND\t"+Encode("/vt opt set enablecombat true"));
            Wait(()=>Setting("EnableCombat"),"direct vTank setting");Refresh(hud);
            Wait(()=>Controls(View(hud,"VT MiniRemote")).Any(c=>(string)c["text"]=="Combat"&&(bool)c["on"]),"reverse setting notification");
            hud.Send("OPEN\t-2147483647");Refresh(hud);Wait(()=>View(hud,"VT MiniRemote")==null,"bar hides MiniRemote");
            hud.Send("OPEN\t-2147483647");Refresh(hud);Wait(()=>View(hud,"VT MiniRemote")!=null,"bar reopens MiniRemote");
            // The original list opens every HUD (including texture-backed HSM bars).
            hud.Send("OPEN\t1");Refresh(hud);Wait(()=>View(hud,"Virindi UIs")!=null,"HUD chooser");
            var chooser=View(hud,"Virindi UIs");var list=Controls(chooser).Single(c=>(string)c["kind"]=="list");
            int count=((IEnumerable)list["rows"]).Cast<object>().Count();
            for(int i=1;i<count;i++)hud.Send("INPUT\t"+chooser["id"]+"\t"+list["id"]+"\tcell\t"+i+"\t0");
            hud.Send("TICK");Refresh(hud);
            Wait(()=>hud.Views.Count>=7,"all original HUDs open");
            string cmp=Path.Combine(Path.GetDirectoryName(args[0]),"VirindiItemTool","Decal Plugins","Virindi Item Tool","Comps","Test","Alice.cmp");
            Directory.CreateDirectory(Path.GetDirectoryName(cmp));
            using(var writer=new BinaryWriter(File.Create(cmp)))
            {writer.Write(429501441);writer.Write(1);writer.Write((byte)1);writer.Write(0);writer.Write(0);writer.Write(100683029);writer.Write((byte)11);writer.Write(Encoding.ASCII.GetBytes("Lead Scarab"));writer.Write(50);writer.Write((byte)0);}
            var item=new Peer(args[0],args[1],args[5],"VirindiItemTool","VirindiItemTool.PluginCore");Initialize(item,args[4],true);
            Wait(()=>States.ContainsKey("VirindiItemTool")&&States["VirindiItemTool"].ContainsKey("components")&&((IEnumerable)States["VirindiItemTool"]["components"]).Cast<object>().Count()==1,"original Item Tool component service");
            Refresh(hud);Wait(()=>Controls(View(hud,"VIT Comps HUD")).Any(c=>c.ContainsKey("art")&&(string)c["art"]=="100683029"),"original Item Tool HUD receives component icon");
            hud.Send("CHAT\t7\t"+Encode("You cast Strength Self on yourself."));
            hud.Send("CHAT\t2\t"+Encode("Bob says, hello."));
            Refresh(hud);Thread.Sleep(150);Pump();
            foreach(var v in hud.Views.Values)File.WriteAllText(Path.Combine(Path.GetDirectoryName(args[0]),((string)v["title"]).Replace('/','_')+".json"),Json.Serialize(v));
            File.WriteAllLines(Path.Combine(Path.GetDirectoryName(args[0]),"HUDs-bar.txt"),hud.Log.Where(s=>s.StartsWith("BAR\t")));
            Peer mag=null;
            if(args.Length>7&&!string.IsNullOrEmpty(args[7]))
            {
                mag=new Peer(args[0],args[1],args[7],"MagTools","MagTools.PluginCore");Initialize(mag,args[4],true);
                Wait(()=>mag.Ready,"MagTools starts");
                if(!String.IsNullOrEmpty(PortalDat))
                {
                    mag.Send("MAGTEST\tspells\t"+Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.ProgramFilesX86),"Decal 3.0","Decal.FileService.dll"));
                    Wait(()=>mag.Log.Any(s=>s.StartsWith("MAGSPELLS verified ")),"MagTools spell metadata matches original FileService",10000);
                }
                foreach(var provider in new[]{tank,item})
                    mag.Send("SHAREDSTATE\t"+provider.Role+"\t"+provider.Process.Id+"\t"+Encode(Json.Serialize(States[provider.Role])));
                mag.Send("OPEN\t1");Refresh(mag);Wait(()=>View(mag,"Mag-Tools")!=null,"original MagTools opens from bar");
                string profile=Path.Combine(Path.GetDirectoryName(args[0]),"uTank2","Shared.utl");
                File.WriteAllText(profile,"UTL\n1\n1\nProbe rule\n\n0;1;1\n15\nClay Figurine\n1\n");
                // Refresh the original file selector without restarting the macro.
                tank.Send("COMMAND\t"+Encode("/vt loot load Shared.utl"));
                Wait(()=>tank.Log.Any(s=>s.StartsWith("TEXT\t")&&Decode(s.Substring(5)).Contains("Shared.utl successful")),"vTank loads test loot rule");
                if(oracle!=null)
                {
                    Wait(()=>States["uTank2"].ContainsKey("Loot") && (string)States["uTank2"]["Loot"]=="Shared.utl","vTank publishes loot profile");
                    CheckOracle(oracle,true);
                    Wait(()=>oracle.Log.Any(l=>l.StartsWith("TEXT\t")&&Decode(l.Substring(5)).Contains("loot Shared.utl")),"Oracle sees changed loot profile");
                }
                foreach(var p in new[]{tank,mag})
                {
                    p.Send("OBJECT\t51\t"+Encode("Clay Figurine")+"\t16\t0\t0\t-21.5\t-1.8\t32\t90\t12\t218103808\t1");
                    p.Send("IDENT\t51\tI1\t16\tI19\t100");
                }
                tank.Send("TICK");mag.Send("TICK");
                backlogNextMagQuery=true;
                mag.Send("MAGTEST\trule\t51");
                Wait(()=>mag.Log.Contains("MAGRULE True False Probe rule"),"original MagTools item-info query uses active vTank rule");
                Wait(()=>mag.Log.Contains("MAGORDER 768"),"queued input drains in order after the loot callback");
                if(mag.Log.IndexOf("MAGORDER 768")<mag.Log.IndexOf("MAGRULE True False Probe rule"))
                    throw new Exception("World input was dispatched inside a synchronous loot callback");
                // Transfer >128 KiB using the same parser and original Classic Looter.
                string large=Path.Combine(Path.GetDirectoryName(args[0]),"Large.utl");
                File.WriteAllText(large,File.ReadAllText(profile)+"TestPadding\n180000\n"+new string('x',180000));
                mag.Send("MAGTEST\tprofile\t"+large+"\t51");
                Wait(()=>mag.Log.Contains("MAGPROFILE True Probe rule"),"independent MagTools loot profile with chunked transfer",10000);
                mag.Send("MAGTEST\trule\t51");
                Wait(()=>mag.Log.Count(s=>s=="MAGRULE True False Probe rule")==2,"standalone profile leaves active vTank rules intact");
                string invalid=Path.Combine(Path.GetDirectoryName(args[0]),"Invalid.utl");File.WriteAllText(invalid,"UTL\n2\n0\n");
                mag.Send("MAGTEST\tinvalidprofile\t"+invalid);
                Wait(()=>mag.Log.Contains("MAGPROFILE invalid rejected"),"invalid profiles report failure instead of partial rules");
                foreach(var p in new[]{tank,mag})p.Send("OBJECT\t52\t"+Encode("Clay Figurine")+"\t16\t0\t0\t-21.5\t-1.8\t32\t90\t12\t218103808\t1");
                tank.Send("TICK");mag.Send("MAGTEST\trule\t52");
                Wait(()=>mag.Log.Count(s=>s=="MAGRULE True False Probe rule")==3,"name-only loot rules do not wait for identification");
                if(mag.Log.Contains("ACTION\t43\tID\t52\t0"))throw new Exception("Unnecessary identification for a name-only rule");
                mag.Send("MAGTEST\tactivity");
                Wait(()=>mag.Log.Contains("MAGACTIVITY listening"),"Item Tool event subscription");
                item.Send("OBJECT\t53\t"+Encode("Pyreal")+"\t16\t43\t0\t0\t0\t0\t0\t0\t218103808\t273\t218103810\t43\t218103814\t5000\t218103834\t128\tDESC\t20480\t0\t0");
                item.Send("VENDOR\t55\t-1\t0\t100000\t1\t0.5\t1");
                item.Send("STOCK\t200\t"+Encode("Lead Scarab")+"\t9\t0\t0\t0\t0\t0\t0\t0\t218103808\t700\t218103834\t4096\t19\t25\tDESC\t8\t0\t0\t-1");
                item.Send("ENDVENDOR");
                mag.Send("MAGTEST\tbuy\tLead Scarab\t5");
                Wait(()=>mag.Log.Contains("MAGBUY True"),"original Item Tool accepts shared buy request");
                for(int frame=0;frame<5;frame++)item.Send("TICK");
                Wait(()=>item.Log.Contains("ACTION\t43\tBUY\t55\t0\t200:5"),"shared request uses actual Item Tool vendor purchase");
                Wait(()=>mag.Log.Contains("MAGACTIVITY SellingBuying"),"Item Tool busy event arrives in MagTools");
                // Deliver the inventory/coin changes a successful vendor buy produces.
                for(int bought=201;bought<=205;bought++)item.Send("OBJECT\t"+bought+"\t"+Encode("Lead Scarab")+"\t9\t43\t0\t0\t0\t0\t0\t0\t218103808\t700\t218103810\t43\t218103834\t4096\tDESC\t16392\t0\t0");
                item.Send("OBJECT\t53\t"+Encode("Pyreal")+"\t16\t43\t0\t0\t0\t0\t0\t0\t218103808\t273\t218103810\t43\t218103814\t4875\t218103834\t128\tDESC\t20480\t0\t0");
                for(int frame=0;frame<8;frame++)item.Send("TICK");
                Wait(()=>mag.Log.Contains("MAGACTIVITY Idle"),"Item Tool completion arrives in MagTools",10000);
                string identify=Path.Combine(Path.GetDirectoryName(profile),"Identify.utl");
                File.WriteAllText(identify,"UTL\n1\n1\nIdentified rule\n\n0;1;3\n7\n50\n106\n");
                tank.Send("COMMAND\t"+Encode("/vt loot load Identify.utl"));
                Wait(()=>tank.Log.Any(s=>s.StartsWith("TEXT\t")&&Decode(s.Substring(5)).Contains("Identify.utl successful")),"load appraisal-dependent rule");
                foreach(var p in new[]{tank,mag})p.Send("OBJECT\t54\t"+Encode("Probe sword")+"\t1\t0\t0\t-21.5\t-1.8\t32\t90\t12\t218103808\t1");
                tank.Send("TICK");mag.Send("MAGTEST\trule\t54");mag.Send("TICK");
                Wait(()=>mag.Log.Contains("ACTION\t43\tID\t54\t0"),"MagTools queues required appraisal");
                mag.Send("IDENT\t54\tI106\t100");mag.Send("TICK");mag.Send("MAGTEST\tcheckpoint\tlocal-id");
                Wait(()=>mag.Log.Contains("MAGCHECK local-id"),"consumer appraisal precedes provider");
                if(mag.Log.Contains("MAGRULE True False Identified rule"))throw new Exception("Loot completed before provider appraisal");
                tank.Send("IDENT\t54\tI106\t100");tank.Send("TICK");mag.Send("TICK");
                Wait(()=>mag.Log.Contains("MAGRULE True False Identified rule"),"delayed provider appraisal completes original MagTools callback");
                tank.Send("COMMAND\t"+Encode("/vt loot load Shared.utl"));
                Wait(()=>tank.Log.Count(s=>s.StartsWith("TEXT\t")&&Decode(s.Substring(5)).Contains("Shared.utl successful"))==2,"restore active rule after appraisal check");
                Console.WriteLine("Verified original MagTools bar, original item-info loot decision, independent large loot profile and Item Tool request.");
            }
            tank.Send("LOGOFF");tank.Send("TICK");
            Wait(()=>!(bool)States["uTank2"]["online"],"vTank logout clears shared availability");
            CheckOracle(oracle,false);
            if(mag!=null){mag.Send("MAGTEST\toffline");Wait(()=>mag.Log.Contains("MAGOFFLINE verified"),"MagTools rejects offline provider");}
            hud.Send("LOGOFF");Wait(()=>View(hud,"VT MiniRemote")==null,"HUDs logout releases views before another repaint");
            int completed=hud.Log.Count(s=>s=="VIEWSEND");
            Refresh(hud);
            Wait(()=>hud.Log.Count(s=>s=="VIEWSEND")>completed,"offline HUDs frame completion");
            if(View(hud,"VT MiniRemote")!=null)throw new Exception("Previous character's MiniRemote reappeared while logged out");
            Initialize(hud,args[4],false);Refresh(hud);
            Wait(()=>View(hud,"VT MiniRemote")!=null,"saved MiniRemote activation restored on relog");
            Initialize(tank,args[4],false);Wait(()=>(bool)States["uTank2"]["online"],"provider reconnect");
            CheckOracle(oracle,true);
            if(oracle!=null && oracle.Log.Any(l=>l.StartsWith("TEXT\t")&&Decode(l.Substring(5)).Contains("Exception")))
                throw new Exception("Oracle caught an exception. Inspect OracleOfDereth.log.");
            if(mag!=null)
            {
                tank.Send("OBJECT\t51\t"+Encode("Clay Figurine")+"\t16\t0\t0\t-21.5\t-1.8\t32\t90\t12\t218103808\t1");
                tank.Send("TICK");mag.Send("MAGTEST\trule\t51");
                Wait(()=>mag.Log.Count(s=>s=="MAGRULE True False Probe rule")==4,"MagTools reconnects to the current vTank session");
            }
            Refresh(hud);Thread.Sleep(100);Pump();Click(hud,"On");Wait(()=>(bool)States["uTank2"]["macro"],"remote controls reconnected provider");
            Click(hud,"On");Wait(()=>!(bool)States["uTank2"]["macro"],"stop reconnected provider");
            tank.Send("COMMAND\t"+Encode("/vt opt set enablecombat true"));
            Wait(()=>Setting("EnableCombat"),"combat enabled for HUD login");
            hud.Send("SHAREDSESSION\t2");hud.Send("LOGOFF");Refresh(hud);
            Wait(()=>View(hud,RemoteWindow)==null,"close previous character's MiniRemote");
            Initialize(hud,args[4],false,"SHAREDSTATE\tuTank2\t"+tank.Process.Id+"\t"+Encode(Json.Serialize(States["uTank2"])));
            Wait(()=>Shows(hud,RemoteWindow,"Combat",true),"restore open MiniRemote when vTank state arrives during login");
            if(Peers.SelectMany(p=>p.Log).Any(s=>s.Contains("MissingMethodException")||s.Contains("TypeLoadException")||s.Contains("NullReferenceException")))throw new Exception("Original plugin runtime error; inspect logs");
            Console.WriteLine("PASS: original HUDs + Item Tool services, MiniRemote bar/persistence, live vTank settings/macro/buff/follow/target lock, late provider and reconnect.");
            return 0;
        }
        catch(Exception e){Console.Error.WriteLine(e);return 1;}
        finally{foreach(var peer in Peers)peer.Dispose();}
    }
}
