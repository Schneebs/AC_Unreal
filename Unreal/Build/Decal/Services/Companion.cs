using System;
using System.Collections.Generic;
using System.Drawing;
using System.IO;
using System.Linq;
using System.Reflection;
using System.Windows.Forms;
using VirindiViewService;
using Decal.Adapter;

// Plugins read Decal registration and profile locations.
// Bind their registry references to this process-local view, leaving Windows
// registry and any retail plugin installation untouched.
namespace Legacy
{
    public static class TankSteering
    {
        public static int MappedKey(string name){return DesktopContext.Key(name);}
        // Leave the original direction comparison and key handling intact.
        public static double TrackBearing(double degrees)
        {
            if(!double.IsNaN(degrees)&&!double.IsInfinity(degrees))
                Companion.SetTurnBearing((int)Math.Round(((degrees%360+360)%360)*1000)%360000);
            return degrees;
        }
    }
    public static class Interop
    {
        public static int ReleaseComObject(object value)
        {
            // Legacy COM wrappers are ordinary managed objects in this host.
            if(value==null||!System.Runtime.InteropServices.Marshal.IsComObject(value))return 0;
            return System.Runtime.InteropServices.Marshal.ReleaseComObject(value);
        }
    }
    public static class Folders
    {
        public static string PluginLocation(Assembly assembly)
        {return assembly==Service.Plugin?Path.Combine(Companion.DirectoryPath,Path.GetFileName(Service.PluginFile)):assembly.Location;}
        public static string InstalledLocation(Assembly assembly)
        {return assembly==Service.Plugin?Service.PluginFile:assembly.Location;}
        public static System.Diagnostics.FileVersionInfo Version(string path) {return System.Diagnostics.FileVersionInfo.GetVersionInfo(string.IsNullOrEmpty(path)?Service.PluginFile:path);}
        public static string GetFolderPath(Environment.SpecialFolder folder) { return Companion.DirectoryPath; }
    }
    public static class Registry
    {
        public static readonly RegistryKey LocalMachine = new RegistryKey("");
        public static readonly RegistryKey CurrentUser = new RegistryKey("");
        internal const string Plugins=@"Software\Decal\Plugins";
        internal static readonly Dictionary<string,Dictionary<string,object>> Rows=
            new Dictionary<string,Dictionary<string,object>>(StringComparer.OrdinalIgnoreCase);

        internal static Dictionary<string,object> Add(string id)
        {
            Dictionary<string,object> values;
            if(!Rows.TryGetValue(id,out values))Rows[id]=values=new Dictionary<string,object>(StringComparer.OrdinalIgnoreCase);
            return values;
        }

        internal static void ReadCatalog(TextReader input)
        {
            DecalHost.Output.WriteLine("REGISTRY");
            for(;;)
            {
                string line=input.ReadLine();
                if(line==null)throw new EndOfStreamException("Decal catalog transfer interrupted.");
                if(line=="ENDREG")return;
                var f=line.Split('\t');
                if(DesktopContext.Apply(f))continue;
                if(f.Length==2 && f[0]=="PORTALART")
                {
                    var ids=Convert.FromBase64String(f[1]);
                    for(int i=0;i+4<=ids.Length;i+=4)Service.PortalImages.Add(BitConverter.ToInt32(ids,i));
                    continue;
                }
                Guid guid;
                if(f.Length!=7 || f[0]!="REG" || !Guid.TryParse(f[1],out guid))throw new InvalidDataException("Invalid Decal catalog record.");
                var row=Add(guid.ToString("B"));
                row[""]=DecalHost.Decode(f[2]);
                row["Object"]=DecalHost.Decode(f[3]);
                row["Assembly"]=DecalHost.Decode(f[4]);
                row["Enabled"]=f[5]=="1"?1:0;
                row["Path"]=DecalHost.Decode(f[6]);
            }
        }
    }
    public sealed class RegistryKey : IDisposable
    {
        readonly string path;
        public RegistryKey(string name) { path = name; }
        public static RegistryKey OpenBaseKey(Microsoft.Win32.RegistryHive hive,Microsoft.Win32.RegistryView view)
        {
            // The client already merged these hives and both bitness views in its read-only catalog.
            if(hive==Microsoft.Win32.RegistryHive.LocalMachine)return Registry.LocalMachine;
            if(hive==Microsoft.Win32.RegistryHive.CurrentUser)return Registry.CurrentUser;
            return new RegistryKey("Unavailable");
        }
        public RegistryKey OpenSubKey(string name) { return OpenSubKey(name,false); }
        public RegistryKey OpenSubKey(string name,bool write)
        {
            var sub = (path + "\\" + name).Trim('\\');
            return (sub.Equals("Software",StringComparison.OrdinalIgnoreCase) || sub.Equals(@"Software\Decal",StringComparison.OrdinalIgnoreCase) ||
                sub.Equals(Registry.Plugins,StringComparison.OrdinalIgnoreCase) || sub.Equals(@"Software\Decal\Agent",StringComparison.OrdinalIgnoreCase) ||
                sub.Equals(TankLooter.Root,StringComparison.OrdinalIgnoreCase) ||
                (TankLooter.Registration.Count>0 && sub.Equals(TankLooter.Root+"\\"+TankLooter.Id,StringComparison.OrdinalIgnoreCase)) ||
                (sub.StartsWith(Registry.Plugins+"\\",StringComparison.OrdinalIgnoreCase) && Registry.Rows.ContainsKey(sub.Substring(Registry.Plugins.Length+1)))) ?
                new RegistryKey(sub) : null;
        }
        public string[] GetSubKeyNames()
        {
            if(path.Equals(TankLooter.Root,StringComparison.OrdinalIgnoreCase))return TankLooter.Registration.Count>0?new[]{TankLooter.Id}:new string[0];
            if(path.Length==0)return new[]{"Software"};
            if(path.Equals(Registry.Plugins,StringComparison.OrdinalIgnoreCase))return Registry.Rows.Keys.ToArray();
            if(path.Equals(@"Software\Decal",StringComparison.OrdinalIgnoreCase))return new[]{"Agent","Plugins","LootPlugins"};
            if(path.Equals("Software",StringComparison.OrdinalIgnoreCase))return new[]{"Decal"};
            return new string[0];
        }
        public int SubKeyCount { get { return GetSubKeyNames().Length; } }
        public string[] GetValueNames()
        {
            if(path.Equals(TankLooter.Root+"\\"+TankLooter.Id,StringComparison.OrdinalIgnoreCase))return TankLooter.Registration.Keys.ToArray();
            if(path.StartsWith(Registry.Plugins+"\\",StringComparison.OrdinalIgnoreCase))
                return Registry.Rows[path.Substring(Registry.Plugins.Length+1)].Keys.ToArray();
            return new string[0];
        }
        public int ValueCount { get { return GetValueNames().Length; } }
        public object GetValue(string key) { return GetValue(key,null); }
        public object GetValue(string key,object fallback)
        {
            if(path.Equals(TankLooter.Root+"\\"+TankLooter.Id,StringComparison.OrdinalIgnoreCase))
                return TankLooter.Registration.TryGetValue(key??"",out var entry)?entry:fallback;
            if(path.StartsWith(Registry.Plugins+"\\",StringComparison.OrdinalIgnoreCase))
            {
                object value;
                if(Registry.Rows[path.Substring(Registry.Plugins.Length+1)].TryGetValue(key??"",out value))return value;
            }
            return fallback;
        }
        public Microsoft.Win32.RegistryValueKind GetValueKind(string key)
        {
            var value=GetValue(key);
            if(value==null)return Microsoft.Win32.RegistryValueKind.Unknown;
            return value is int ? Microsoft.Win32.RegistryValueKind.DWord : Microsoft.Win32.RegistryValueKind.String;
        }
        public void SetValue(string key,object value,Microsoft.Win32.RegistryValueKind kind) { }
        public void Close() {}
        public void Dispose() {}
    }
}

internal static class Companion
{
    internal static string DirectoryPath;
    static readonly HashSet<string> warnings = new HashSet<string>();
    static Form window;
    static int movement;
    static int? turnBearing;
    static long nextMovement;
    internal static void MovementBit(int bit,bool down)
    {
        int next=down?movement|bit:movement&~bit;
        if(next==movement)return;
        movement=next;
        PublishMovement();
    }
    internal static void SetTurnBearing(int bearing)
    {
        if(turnBearing==bearing)return;
        turnBearing=bearing;
        if((movement&24)!=0)PublishMovement();
    }
    internal static void ResetMovement(){movement=0;turnBearing=null;nextMovement=0;}
    internal static void ReleaseMappedKeys()
    {
        if(movement==0)return;
        ResetMovement();PublishMovement();
    }
    static void PublishMovement()
    {
        var player=CoreManager.Current.CharacterFilter;
        if(player.InWorld)
        {
            string bearing=(movement&24)!=0&&turnBearing.HasValue?"\t"+turnBearing.Value:"";
            DecalHost.Output.WriteLine("ACTION\t"+player.Id+"\tLOCOMOTION\t"+movement+"\t0"+bearing);
        }
        nextMovement=System.Diagnostics.Stopwatch.GetTimestamp()+System.Diagnostics.Stopwatch.Frequency/4;
    }
    sealed class ClientWindow : Form
    {
        protected override void WndProc(ref System.Windows.Forms.Message message)
        {
            // vTank posts arrow-key transitions to turn and approach, and holds Shift to walk.
            if(Service.Plugin?.GetName().Name=="uTank2" && (message.Msg==0x100||message.Msg==0x101))
            {
                var key=(Keys)(int)message.WParam;
                int bit=DesktopContext.MovementBit((int)key);
                if(bit!=0)MovementBit(bit,message.Msg==0x100);
            }
            base.WndProc(ref message);
        }
    }

    internal static IntPtr WindowHandle { get { return window?.Handle ?? IntPtr.Zero; } }
    internal static void SetClientArea(System.Drawing.Size size)
    {
        if(window!=null && size.Width>0 && size.Height>0 && window.ClientSize!=size)window.ClientSize=size;
    }
    internal static void Unsupported(string feature)
    {
        lock(warnings) if(warnings.Add(feature)) DecalHost.Display("Decal compatibility unavailable for " + feature + ".");
    }
    internal static void Request(string verb,int id,int target=0)
    {
        var player=CoreManager.Current.CharacterFilter;
        if(player.InWorld)DecalHost.Output.WriteLine("ACTION\t"+player.Id+"\t"+verb+"\t"+id+"\t"+target);
    }

    internal static void LoadTables(TextReader input)
    {
        var files=(Decal.Filters.FileService)CoreManager.Current.FileService;
        DecalHost.Output.WriteLine("TABLES");
        for(;;)
        {
            string line=input.ReadLine();
            if(line==null) throw new EndOfStreamException("Spell data was unavailable.");
            if(line=="ENDTABLES")break;
            var f=line.Split('\t');
            if(DesktopContext.Apply(f))continue;
            if(f[0]=="SPELL" && f.Length>=9)
            {
                int flags=int.Parse(f[5]);
                var spell=new Decal.Filters.Spell { Id=int.Parse(f[1]),Name=System.Text.Encoding.UTF8.GetString(Convert.FromBase64String(f[2])),
                    School=Decal.Filters.SpellSchool.GetById(int.Parse(f[3])),Family=int.Parse(f[4]),Flags=flags,IsFellowship=(flags&8192)!=0,
                    IsOffensive=(flags&1)!=0,IsUntargetted=(flags&8)!=0,Difficulty=int.Parse(f[6]),
                    Duration=double.Parse(f[7],System.Globalization.CultureInfo.InvariantCulture) };
                if(f.Length>=11)
                {
                    spell.Unknown1=float.Parse(f[9],System.Globalization.CultureInfo.InvariantCulture);
                    spell.Unknown2=float.Parse(f[10],System.Globalization.CultureInfo.InvariantCulture);
                }
                foreach(string c in f[8].Split(new[]{','},StringSplitOptions.RemoveEmptyEntries))spell.ComponentIDs.Rows.Add(int.Parse(c));
                files.SpellTable.Rows.Add(spell);
            }
            else if(f[0]=="COMPONENT" && f.Length>=4)
            {
                // Older senders supplied only the one-based sort key. The DAT has
                // a separate, zero-based component category used by FileService.
                int sortKey=int.Parse(f[3]);
                files.ComponentTable.Rows.Add(new Decal.Filters.Component {
                    Id=int.Parse(f[1]),Name=DecalHost.Decode(f[2]),SortKey=sortKey,
                    Type=Decal.Filters.ComponentType.GetById(f.Length>=7?int.Parse(f[6]):sortKey-1),
                    Word=f.Length>=5?DecalHost.Decode(f[4]):string.Empty,IconId=f.Length>=6?int.Parse(f[5]):0,
                    GestureId=f.Length>=8?int.Parse(f[7]):0,
                    GestureSpeed=f.Length>=9?float.Parse(f[8],System.Globalization.CultureInfo.InvariantCulture):0,
                    BurnRate=f.Length>=10?float.Parse(f[9],System.Globalization.CultureInfo.InvariantCulture):0 });
            }
            else if(f[0]=="MATERIAL")
                files.MaterialTable.Rows.Add(new Decal.Filters.Material {Id=int.Parse(f[1]),Name=DecalHost.Decode(f[2])});
            else if(f[0]=="SPECIES")
                files.SpeciesTable.Rows.Add(new Decal.Filters.Species {Id=int.Parse(f[1]),Name=DecalHost.Decode(f[2])});
            else if(f[0]=="SKILLDEF")
                files.SkillTable.Rows.Add(new Decal.Filters.Skill {Id=int.Parse(f[1]),Name=DecalHost.Decode(f[2]),Description=DecalHost.Decode(f[3]),
                    CreditsToTrain=int.Parse(f[4]),CreditsToSpecialize=int.Parse(f[5]),Attribute1Id=int.Parse(f[6]),Attribute2Id=int.Parse(f[7]),AttributeDivisor=int.Parse(f[8])});
        }
        files.SkillTable.Rows.Sort((a,b)=>a.Id.CompareTo(b.Id));
        files.MaterialTable.Rows.Sort((a,b)=>a.Id.CompareTo(b.Id));
        files.SpeciesTable.Rows.Sort((a,b)=>a.Id.CompareTo(b.Id));
        SpellDetails.Load(files.SpellTable);
        if(files.SpellTable.Length==0) throw new InvalidDataException("Virindi Tank requires a loaded spell table.");
    }
    internal static void SeedTankFiles(string source,string destination,bool profiles)
    {
        var extensions=new HashSet<string>(new[]{".usd",".nav",".met",".utl",".cdf",".ast"},StringComparer.OrdinalIgnoreCase);
        // Older hosts may already have generated per-character defaults in this folder.
        // Keep edited copies and expose colliding retail profiles by name on first import.
        string marker=Path.Combine(destination,".imported-retail-profiles");
        bool first=profiles&&!File.Exists(marker),complete=true;
        foreach(var path in Directory.EnumerateFiles(source))
        {
            var entry=new FileInfo(path);
            string ext=entry.Extension;
            if(!entry.Name.Equals("gameinfodb.ugd",StringComparison.OrdinalIgnoreCase)&&!(profiles&&extensions.Contains(ext)))continue;
            if((entry.Attributes&FileAttributes.ReparsePoint)!=0||string.IsNullOrEmpty(Path.GetFileNameWithoutExtension(path)))continue;
            string local=Path.Combine(destination,entry.Name);
            string temp=null;
            try
            {
                if(File.Exists(local))
                {
                    if(!first||!new[]{".usd",".nav",".met",".utl"}.Contains(ext,StringComparer.OrdinalIgnoreCase))continue;
                    string alternate=Path.Combine(destination,"Retail "+entry.Name.TrimStart('-'));
                    if(File.Exists(alternate))continue;
                    if(entry.Length==new FileInfo(local).Length)
                    {
                        using(var sha=System.Security.Cryptography.SHA256.Create())
                        using(var installed=entry.OpenRead())
                        using(var existing=File.OpenRead(local))
                            if(sha.ComputeHash(installed).SequenceEqual(sha.ComputeHash(existing)))continue;
                    }
                    local=alternate;
                }
                temp=local+"."+Guid.NewGuid().ToString("N")+".tmp";
                entry.CopyTo(temp);
                File.SetAttributes(temp,FileAttributes.Normal);
                try{File.Move(temp,local);}catch(IOException) when(File.Exists(local)){}
            }
            catch(IOException ex){complete=false;DecalHost.Display("Could not import "+entry.Name+": "+ex.Message);}
            catch(UnauthorizedAccessException ex){complete=false;DecalHost.Display("Could not import "+entry.Name+": "+ex.Message);}
            finally{if(temp!=null&&File.Exists(temp))File.Delete(temp);}
        }
        if(first&&complete)using(File.Open(marker,FileMode.OpenOrCreate,FileAccess.Write,FileShare.ReadWrite)){}
    }
    // A host from before profile import can have a generated, empty [By char]
    // profile and its own CDF. Restore just the macro choice on that character.
    internal static void RestoreTankMacro(string source,string destination,string character,string server)
    {
        var defaultName="--"+character+"_"+server+".usd";
        var cdf=server+"_"+character+".cdf";
        if(!SafeName(cdf)||!SafeName(defaultName))return;
        var local=Path.Combine(destination,cdf);
        var retail=Path.Combine(source,cdf);
        var backup=local+".before-retail-import";
        if(!File.Exists(local)||!File.Exists(retail)||File.Exists(backup))return;
        string temp=null;
        try
        {
            var choices=File.ReadAllLines(local);
            var installed=File.ReadAllLines(retail);
            if(choices.Length<2||installed.Length<2||choices[0]!="uTank2 CDF 1.0"||installed[0]!=choices[0]||
                !String.Equals(choices[1],defaultName,StringComparison.OrdinalIgnoreCase))return;
            string selected=installed[1];
            if(!SafeName(selected)||!selected.EndsWith(".usd",StringComparison.OrdinalIgnoreCase))return;
            if(BoundItemCount(Path.Combine(destination,defaultName))!=0)return;
            int configured=BoundItemCount(Path.Combine(source,selected));
            if(configured<=0)return;
            if(BoundItemCount(Path.Combine(destination,selected))<=0)
            {
                selected="Retail "+selected.TrimStart('-');
                if(BoundItemCount(Path.Combine(destination,selected))<=0)return;
            }
            choices[1]=selected;
            temp=local+"."+Guid.NewGuid().ToString("N")+".tmp";
            File.WriteAllLines(temp,choices);
            File.Replace(temp,local,backup);
            DecalHost.Display("Restored vTank equipment and consumable profile: "+selected);
        }
        catch(IOException ex){DecalHost.Display("Could not restore vTank profile: "+ex.Message);}
        catch(UnauthorizedAccessException ex){DecalHost.Display("Could not restore vTank profile: "+ex.Message);}
        finally{if(temp!=null&&File.Exists(temp))File.Delete(temp);}
    }
    static bool SafeName(string value){return !String.IsNullOrEmpty(value)&&value.IndexOfAny(Path.GetInvalidFileNameChars())<0&&value!="."&&value!="..";}
    static int BoundItemCount(string path)
    {
        var file=new FileInfo(path);
        if(!file.Exists||file.Length>8*1024*1024)return -1;
        var lines=File.ReadAllLines(path);
        int total=0;
        foreach(string table in new[]{"AssistItems","BuffedItems","GemFoodItems"})
        {
            int i=Array.IndexOf(lines,table);
            // These VT tables have two columns, two type descriptors, then the row count.
            if(i<0||i+6>=lines.Length||lines[i+1]!="2"||!int.TryParse(lines[i+6],out int n)||n<0||n>100000)return -1;
            total+=n;
        }
        return total;
    }
    // Copy defaults only once. A second client logging in concurrently must
    // never see a partial file or overwrite the player's compatibility profile.
    static void SeedProfileFile(string source,string name)
    {
        string file=Path.Combine(source,name);
        string destination=Path.Combine(DirectoryPath,name);
        if(!File.Exists(file)||File.Exists(destination))return;
        string staging=Path.Combine(DirectoryPath,Guid.NewGuid().ToString("N")+".tmp");
        try
        {
            File.Copy(file,staging);
            try{File.Move(staging,destination);}
            catch(IOException) when(File.Exists(destination)){}
        }
        finally{File.Delete(staging);}
    }
    internal static void Prepare(string name,string source)
    {
        Service.Headless = Assembly.GetEntryAssembly() != typeof(Companion).Assembly;
        Service.Output = text=>DecalHost.Display(text,true);
        string root = Service.Headless ? AppDomain.CurrentDomain.BaseDirectory :
            Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),"ACUnreal","Decal");
        DirectoryPath=Path.Combine(root,name)+Path.DirectorySeparatorChar;
        Directory.CreateDirectory(DirectoryPath);
        if(name==SharedPlugins.Target)
        {
            // The original HUD writes character profiles alongside its effects table.
            string data=Directory.CreateDirectory(Path.Combine(DirectoryPath,"Data")).FullName;
            string effects=Path.Combine(source,"Data","effects.dat");
            if(File.Exists(effects))
            {
                string temp=Path.Combine(data,Guid.NewGuid().ToString("N")+".tmp");
                string dest=Path.Combine(data,"effects.dat");
                try
                {
                    File.Copy(effects,temp);
                    try{File.Move(temp,dest);}
                    catch(IOException) when(File.Exists(dest)){File.Replace(temp,dest,null);}
                }
                finally{File.Delete(temp);}
            }
        }
        if(name=="DCS")SeedProfileFile(source,"dcs.xml");
        if(name=="ChaosHelper")
        {
            Directory.CreateDirectory(Path.Combine(DirectoryPath,"Asheron's Call"));
            SeedProfileFile(source,"chaoshelper.ini");
        }
        if(name=="TreeStats")
        {
            // The VVS view opens its toolbar artwork relative to Extension.Path.
            var icon=new FileInfo(Path.Combine(source,"icon.bmp"));
            string destination=Path.Combine(DirectoryPath,"icon.bmp");
            if(icon.Exists && icon.Length<=1048576 && !File.Exists(destination))
            {
                try{icon.CopyTo(destination);}
                catch(IOException) when(File.Exists(destination)){}
            }
        }
        if(name=="VirindiWindowTool")Directory.CreateDirectory(Path.Combine(DirectoryPath,"Decal Plugins","Virindi Window Tool"));
        if(name=="Integrator2Client")
        {
            var own=Legacy.Registry.Add("{7882AE88-CB68-4C98-BB94-90204C2D2156}");
            own["Path"]=own["ProfilePath"]=DirectoryPath;
            Legacy.Integrator.PrepareProfile(DirectoryPath);
            // The signature belongs to this exact installed version. The
            // original plugin reads it from its writable profile at startup.
            const string signature="Integrator2Client.signature.txt";
            var installed=new FileInfo(Path.Combine(source,signature));
            if(installed.Exists && installed.Length<=65536)
                installed.CopyTo(Path.Combine(DirectoryPath,signature),true);
        }
        if(!Service.Headless&&(name=="MagTools"||name=="MagFilter"))
        {
            var magName=name=="MagTools"?"Mag-Tools":"Mag-Filter";
            Legacy.MagClient.SeedProfile(Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.MyDocuments),"Decal Plugins",magName),
                Path.Combine(DirectoryPath,"Decal Plugins",magName),magName);
        }
        // Plugins commonly write settings under their own registered Path.
        foreach(var row in Legacy.Registry.Rows.Values)
        {
            if(row.TryGetValue("Assembly",out var filename) && String.Equals(
                Path.GetFileName(filename as string),Path.GetFileName(Service.PluginFile),StringComparison.OrdinalIgnoreCase))
                row["Path"]=row["ProfilePath"]=DirectoryPath;
        }
        // Retail path lookups made by these plugins are redirected to their
        // own writable profiles. Other registrations retain their discovered locations.
        if(name=="uTank2" || name=="GoArrow" || name=="VirindiHUDs" || name=="VirindiGlobalInventory")
        {
            var own=Legacy.Registry.Add(name=="uTank2"?"{642F1F48-16BE-48BF-B1D4-286652C4533E}":name=="GoArrow"?"{5E8D5E3D-C04D-4976-98B6-9A8DCBC4212D}":name=="VirindiGlobalInventory"?"{EB071330-DC65-4302-9CF9-6104B5B4C73B}":"{C6B1DF06-FF20-459E-8302-AA346CBFDA01}");
            own["Path"]=own["ProfilePath"]=DirectoryPath;
        }
        if(name=="VirindiHUDs"&&!Service.Headless)
            foreach(var file in new DirectoryInfo(source).EnumerateFiles("hudsettings*.vdb"))
                if(file.Length<=4194304&&!File.Exists(Path.Combine(DirectoryPath,file.Name)))file.CopyTo(Path.Combine(DirectoryPath,file.Name));
        if(name=="uTank2")
        {
            SeedTankFiles(source,DirectoryPath,!Service.Headless);
        }
        if(name=="GoArrow")
        {
            Directory.CreateDirectory(Path.Combine(DirectoryPath,"Huds"));
            foreach(string relative in new[]{@"Huds\Arrows.zip",@"Huds\DerethMap.zip","locations.xml","cod_locations.xml"})
            {
                var file=new FileInfo(Path.Combine(source,relative));
                string destination=Path.Combine(DirectoryPath,relative);
                if(file.Exists && file.Length<=67108864 && !File.Exists(destination))file.CopyTo(destination);
            }
        }
        Environment.CurrentDirectory=DirectoryPath;
        if(Service.Headless) return;
        // Keep an STA message pump for plugin timers. Slate presents the windows.
        window=new ClientWindow {ShowInTaskbar=false,FormBorderStyle=FormBorderStyle.None};
        SetClientArea(DesktopContext.Window.Size);
        var handle=window.Handle;
    }

    internal static void Pump(TextReader input,Action<string> dispatch)
    {
        if(window==null)
        {
            string line;
            while((line=input.ReadLine())!=null) dispatch(line);
            return;
        }
        using(var lines=new DecalPipeInput(input))
        using(var timer=new System.Windows.Forms.Timer {Interval=20})
        {
            timer.Tick+=(s,e)=>{
                string line;
                for(int i=0;i<200 && (line=lines.Take(false))!=null;i++)dispatch(line);
                Frame();
                if((movement&~4)!=0&&System.Diagnostics.Stopwatch.GetTimestamp()>=nextMovement)PublishMovement();
                if(lines.IsCompleted){Application.ExitThread();}
            };
            timer.Start();
            Application.Run();
            window.Dispose();
            window=null;
        }
    }
    internal static Action Frame=delegate {};

    static HudView launcher;
    internal static void ShowLauncher()
    {
        launcher?.Dispose();
        var layout=new VirindiViewService.Controls.HudFixedLayout();
        var group=new ControlGroup {HeadControl=layout};
        int y=0;
        Action<string,Action> add=(title,open)=>{
            var button=new VirindiViewService.Controls.HudButton {Text=title};
            button.Hit+=(s,e)=>open();
            layout.AddControl(button,new Rectangle(2,y,230,25));
            y+=26;
        };
        foreach(var view in Service.Views.ToArray())add(view.Title,()=>view.Visible=true);
        foreach(var item in Service.HudBarInstance.Items.ToArray())
            add(item.Value.EntryName,()=>Service.HudBarInstance.Click(item.Key));
        foreach(var key in VirindiHotkeySystem.VHotkeySystem.Instance.Registered)
            if(key.Enabled)add(key.HotkeyName,()=>VirindiHotkeySystem.VHotkeySystem.Instance.Invoke(key));
        launcher=new HudView(new ViewProperties {Title="Plugin views",Width=240,Height=Math.Min(420,Math.Max(60,y)),ShowInBar=false},group);
        launcher.Visible=true;
    }
}
