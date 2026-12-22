using System;
using System.Linq;
using System.Text;
using System.Runtime.InteropServices;
using System.Reflection;
using System.IO;
using System.Xml;
using System.Security.Cryptography;
using Decal.Adapter;
using Mono.Cecil;
using Mono.Cecil.Cil;

namespace Legacy
{
    // Retail's character selector and game-window FPS limiter live in acclient.
    // The original plugin owns the command parser, settings, timers and queues.
    public static class MagClient
    {
        // Copy only retail configuration and looter profiles. Logs, character
        // inventories and executables do not belong in the new profile.
        internal static void SeedProfile(string source,string destination,string plugin)
        {
            if(plugin!="Mag-Tools"&&plugin!="Mag-Filter")return;
            try
            {
                var dir=new DirectoryInfo(source);
                if(!dir.Exists||(dir.Attributes&FileAttributes.ReparsePoint)!=0)return;
                Directory.CreateDirectory(destination);
                string marker=Path.Combine(destination,".retail-settings-imported");
                if(File.Exists(marker))return;
                string xml=plugin+".xml";
                foreach(var f in dir.EnumerateFiles().Where(f=>f.Name.Equals(xml,StringComparison.OrdinalIgnoreCase)||
                    plugin=="Mag-Tools"&&f.Extension.Equals(".utl",StringComparison.OrdinalIgnoreCase)))
                {
                    var output=Path.Combine(destination,f.Name);
                    if(File.Exists(output)||(f.Attributes&FileAttributes.ReparsePoint)!=0||f.Length>8*1024*1024)continue;
                    var tmp=output+"."+Guid.NewGuid().ToString("N")+".tmp";
                    try
                    {
                        if(f.Name.Equals(xml,StringComparison.OrdinalIgnoreCase))
                        {
                            var doc=new XmlDocument{XmlResolver=null};
                            using(var reader=XmlReader.Create(f.FullName,new XmlReaderSettings{DtdProcessing=DtdProcessing.Prohibit,XmlResolver=null,MaxCharactersInDocument=8*1024*1024}))doc.Load(reader);
                            if(doc.DocumentElement?.Name!=plugin)continue;
                            using(var sha=SHA1.Create())
                                foreach(XmlAttribute account in doc.SelectNodes("//@AccountName"))
                                    if(account.Value.Length!=0)account.Value="ACUnreal-"+BitConverter.ToString(sha.ComputeHash(Encoding.UTF8.GetBytes(account.Value))).Replace("-","");
                            doc.Save(tmp);
                        }
                        else f.CopyTo(tmp);
                        File.Move(tmp,output);
                    }
                    catch(IOException)when(File.Exists(output)){} // another client won the first import
                    finally{if(File.Exists(tmp))File.Delete(tmp);}
                }
                File.WriteAllText(marker,"1");
            }
            catch(Exception ex)when(ex is IOException||ex is UnauthorizedAccessException||ex is XmlException)
            {DecalHost.Display("Could not import all retail "+plugin+" settings: "+ex.Message);}
        }
        internal static bool ToolsOnline;
        internal static Action<string> WriteClipboard=System.Windows.Forms.Clipboard.SetText;
        public static void CopyExport(string text)
        {
            // WinForms rejects empty text. Allow Mag's exporter to finish its
            // frame callback when no items match, preserving the user's clipboard.
            if(!String.IsNullOrEmpty(text))WriteClipboard(text);
        }
        internal static int ParentPid;
        internal static IntPtr Window;
        [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr window,out uint pid);
        public static IntPtr ViewportWindow(Decal.Adapter.Wrappers.DecalWrapper unused)
        {
            // The native client supplies its own *game* viewport. Never use the
            // active desktop window, a retail window, or an editor window.
            uint pid=0;
            return CoreManager.Current.CharacterFilter.Id!=0 && Window!=IntPtr.Zero && ParentPid>0 &&
                GetWindowThreadProcessId(Window,out pid)!=0 && pid==ParentPid ? Window : Companion.WindowHandle;
        }
        public static bool TryFellowCreate(string command)
        {
            const string prefix="/mt fellow create ";
            if(command==null||!command.StartsWith(prefix,StringComparison.OrdinalIgnoreCase))return false;
            var name=command.Substring(prefix.Length).Trim();
            if(name.Length>0&&name.Length<=80&&!name.Any(Char.IsControl))
                DecalHost.Output.WriteLine("ACTION\t"+CoreManager.Current.CharacterFilter.Id+"\tFELLOWCREATE\t0\t0\t"+Convert.ToBase64String(Encoding.UTF8.GetBytes(name)));
            return true;
        }
        public static void ClickOK(){Companion.Request("DIALOG",0);}
        public static void ClickYes(){Companion.Request("DIALOG",1);}
        public static void ClickNo(){Companion.Request("DIALOG",2);}
        public static void CloseClient(){Companion.Request("CLOSECLIENT",0);}
        public static void MaximizeChat(int x,int y){Companion.Request("CHATSIZE",1);}
        public static void MinimizeChat(int x,int y){Companion.Request("CHATSIZE",0);}
        static int generation, lastFps=-1, lastBackground=-1;
        static int[] ids=Array.Empty<int>();
        public static bool EnterIndex(int index)
        {
            if(generation==0||index<0||index>=ids.Length||ids[index]==0)return false;
            DecalHost.Output.WriteLine("MAGENTER\t"+generation+"\t"+ids[index]);
            generation=0;
            return true;
        }
        public static void Submit(string text)
        {
            var player=CoreManager.Current.CharacterFilter;
            if(!player.InWorld||String.IsNullOrWhiteSpace(text)||text.Length>1024||text.Any(Char.IsControl))return;
            var op=text.StartsWith("/")||text.StartsWith("@")?"CHATCOMMAND":"SAY";
            DecalHost.Output.WriteLine("ACTION\t"+player.Id+"\t"+op+"\t0\t0\t"+Convert.ToBase64String(Encoding.UTF8.GetBytes(text)));
        }
        public static void FrameRates(int active,int background)
        {
            if(lastFps==active&&lastBackground==background)return;
            lastFps=active;lastBackground=background;
            DecalHost.Output.WriteLine("MAGFPS\t"+active+"\t"+background);
        }

        internal static void Bind(ModuleDefinition module,bool filter,bool thwarg=false)
        {
            Action<string,string,string,bool> replace=(type,signature,callback,arg)=>{
                var method=module.GetType(type)?.Methods.SingleOrDefault(m=>m.FullName==signature);
                if(method==null)throw new NotSupportedException("Unrecognized Mag plugin method: "+signature);
                method.Body=new Mono.Cecil.Cil.MethodBody(method);
                var il=method.Body.GetILProcessor();
                if(arg)il.Emit(method.IsStatic?OpCodes.Ldarg_0:OpCodes.Ldarg_1);
                if(callback!=null)il.Emit(OpCodes.Call,module.ImportReference(typeof(MagClient).GetMethod(callback)));
                il.Emit(OpCodes.Ret);
            };
            if(thwarg)
            {
                const string post="Filter.Shared.PostMessageTools";
                replace("ThwargFilter.LoginCharacterTools","System.Boolean ThwargFilter.LoginCharacterTools::LoginByIndex(System.Int32)","EnterIndex",true);
                replace("Filter.Shared.DecalProxy","System.Void Filter.Shared.DecalProxy::DispatchChatToBoxWithPluginIntercept(System.String)","Submit",true);
                foreach(string name in new[]{"SendMsg","SendCharString"})
                    replace(post,"System.Void "+post+"::"+name+"(System.String)","Submit",true);
                replace(post,"System.Void "+post+"::SendEnter()",null,false);
                foreach(string name in new[]{"ClickOK","ClickYes"})
                    replace(post,"System.Void "+post+"::"+name+"()",name,false);
                return;
            }
            if(filter)
            {
                replace("MagFilter.LoginCharacterTools","System.Boolean MagFilter.LoginCharacterTools::LoginByIndex(System.Int32)","EnterIndex",true);
                // Submit as one normal client command. Neither opening an edit box nor
                // pressing Enter on a subsequent frame should touch the desktop.
                replace("Mag.Shared.PostMessageTools","System.Void Mag.Shared.PostMessageTools::SendMsg(System.String)","Submit",true);
                replace("Mag.Shared.PostMessageTools","System.Void Mag.Shared.PostMessageTools::SendEnter()",null,false);
            }
            else
            {
                const string post="Mag.Shared.PostMessageTools";
                var export=module.GetType("MagTools.Inventory.InventoryExporter")?.Methods.FirstOrDefault(m=>m.Name=="ExportObjects" && m.HasBody);
                if(export!=null)
                    foreach(var ins in export.Body.Instructions.Where(i=>(i.Operand as MethodReference)?.FullName=="System.Void System.Windows.Forms.Clipboard::SetText(System.String)"))
                        ins.Operand=module.ImportReference(typeof(MagClient).GetMethod(nameof(CopyExport)));
                foreach(var name in new[]{"ClickOK","ClickYes","ClickNo","SendAltF4"})
                    replace(post,"System.Void "+post+"::"+name+"()",name=="SendAltF4"?"CloseClient":name,false);
                const string size="MagTools.Client.ChatSizeManager";
                foreach(var name in new[]{"Maximize","Minimize"})
                {
                    var method=module.GetType(size).Methods.Single(m=>m.FullName=="System.Boolean "+size+"::"+name+"(System.Boolean)");
                    // Retain the original CurrentState, force flag and boolean result.
                    // Only the physical click that used a hardcoded retail offset changes.
                    var click=method.Body.Instructions.Single(i=>(i.Operand as MethodReference)?.FullName=="System.Void "+post+"::SendMouseClick(System.Int32,System.Int32)");
                    click.Operand=module.ImportReference(typeof(MagClient).GetMethod(name+"Chat"));
                }
                var process=module.GetType("MagTools.PluginCore").Methods.Single(m=>m.FullName=="System.Boolean MagTools.PluginCore::ProcessMTCommand(System.String)");
                BindVendorStockLookup(process);
                var il=process.Body.GetILProcessor();
                var first=process.Body.Instructions[0];
                il.InsertBefore(first,il.Create(OpCodes.Ldarg_1));
                il.InsertBefore(first,il.Create(OpCodes.Call,module.ImportReference(typeof(MagClient).GetMethod("TryFellowCreate"))));
                il.InsertBefore(first,il.Create(OpCodes.Brfalse,first));
                il.InsertBefore(first,il.Create(OpCodes.Ldc_I4_1));
                il.InsertBefore(first,il.Create(OpCodes.Ret));
                foreach(var t in new[]{post,"MagTools.Client.WindowMover","MagTools.Client.WindowFrameRemover","MagTools.PluginCore"})
                    foreach(var m in module.GetType(t).Methods.Where(m=>m.HasBody && (t!="MagTools.PluginCore"||m==process)))
                        foreach(var i in m.Body.Instructions.Where(i=>(i.Operand as MethodReference)?.FullName=="System.IntPtr Decal.Adapter.Wrappers.DecalWrapper::get_Hwnd()"))
                        {i.OpCode=OpCodes.Call;i.Operand=module.ImportReference(typeof(MagClient).GetMethod("ViewportWindow"));}
            }
            var owner=filter?"MagFilter.FrameRateLimiter":"MagTools.Client.FPSManager";
            var frame=module.GetType(owner)?.Methods.SingleOrDefault(m=>m.FullName=="System.Void "+owner+"::Current_RenderFrame(System.Object,System.EventArgs)");
            var settings=module.GetType(filter?"MagFilter.Settings.SettingsManager/CharacterSelectionScreen":"MagTools.Settings.SettingsManager/Misc");
            var active=settings?.Fields.SingleOrDefault(f=>f.Name=="MaxFPS");
            var bg=settings?.Fields.SingleOrDefault(f=>f.Name=="NoFocusFPS");
            if(frame==null||active==null||(!filter&&bg==null))throw new NotSupportedException("Unrecognized Mag FPS manager.");
            var value=frame.Body.Instructions.Select(i=>i.Operand as MethodReference).First(m=>m!=null&&m.Name=="get_Value"&&m.DeclaringType.FullName==active.FieldType.FullName);
            frame.Body=new Mono.Cecil.Cil.MethodBody(frame);
            var code=frame.Body.GetILProcessor();
            code.Emit(OpCodes.Ldsfld,active);code.Emit(OpCodes.Callvirt,value);
            if(filter)code.Emit(OpCodes.Ldc_I4_0);
            else {code.Emit(OpCodes.Ldsfld,bg);code.Emit(OpCodes.Callvirt,value);}
            code.Emit(OpCodes.Call,module.ImportReference(typeof(MagClient).GetMethod("FrameRates")));
            code.Emit(OpCodes.Ret);
        }

        static void BindVendorStockLookup(MethodDefinition process)
        {
            // One retail distribution passes (inventory=true, openContainer=false)
            // to its name lookup for purchases. Upstream corrected those two
            // literals. Match only this command block in the host copy.
            bool buy=false;
            Instruction lookup=null;
            const string find="System.Int32 MagTools.PluginCore::FindIdForName(System.String,System.Boolean,System.Boolean,System.Boolean,System.Boolean,System.Int32)";
            const string add="System.Void Decal.Adapter.Wrappers.HooksWrapper::VendorAddBuyList(System.Int32,System.Int32)";
            foreach(var ins in process.Body.Instructions)
            {
                if(ins.OpCode==OpCodes.Ldstr && ((string)ins.Operand).StartsWith("/mt vendor ",StringComparison.Ordinal))
                {
                    buy=(string)ins.Operand=="/mt vendor addbuy "||(string)ins.Operand=="/mt vendor addbuyp ";
                    lookup=null;
                }
                if(!buy)continue;
                var name=(ins.Operand as MethodReference)?.FullName;
                if(name==find)lookup=ins;
                if(name!=add||lookup==null)continue;
                var skip=lookup.Previous;var partial=skip?.Previous;var environment=partial?.Previous;
                var opened=environment?.Previous;var inventory=opened?.Previous;
                if(skip?.OpCode==OpCodes.Ldc_I4_0&&environment?.OpCode==OpCodes.Ldc_I4_0&&
                    opened?.OpCode==OpCodes.Ldc_I4_0&&inventory?.OpCode==OpCodes.Ldc_I4_1&&
                    partial.OpCode.Name.StartsWith("ldloc",StringComparison.Ordinal))
                {inventory.OpCode=OpCodes.Ldc_I4_0;opened.OpCode=OpCodes.Ldc_I4_1;}
                return;
            }
        }

        static string Decode(string text)=>Encoding.UTF8.GetString(Convert.FromBase64String(text));
        static void Dispatch(int type,bool inbound,params object[] pairs)
        {
            var msg=new Message {Type=type};
            for(int i=0;i<pairs.Length;i+=2)msg.Fields[(string)pairs[i]]=pairs[i+1];
            CoreManager.Current.EchoFilter.Dispatch(msg,inbound);
        }
        internal static void ResetFilter(Extension plugin)
        {
            // Retail unloading the filter discards per-login timers and queued
            // chat. Explicitly release them before changing accounts in this host.
            const BindingFlags flags=BindingFlags.Instance|BindingFlags.NonPublic|BindingFlags.Public;
            foreach(var field in plugin.GetType().GetFields(flags))
            {
                var manager=field.GetValue(plugin);
                if(manager==null||manager.GetType().Namespace!="MagFilter")continue;
                foreach(var timer in manager.GetType().GetFields(flags).Where(t=>t.FieldType==typeof(System.Windows.Forms.Timer)))
                    ((System.Windows.Forms.Timer)timer.GetValue(manager))?.Stop();
                var render=manager.GetType().GetMethod("Current_RenderFrame",flags);
                if(render!=null)CoreManager.Current.RenderFrame-=(EventHandler<EventArgs>)Delegate.CreateDelegate(typeof(EventHandler<EventArgs>),manager,render);
            }
            CoreManager.Current.Terminate();
        }
        internal static bool Receive(string[] f)
        {
            if(f[0]=="MAGCLEAR"){generation=0;ids=Array.Empty<int>();return true;}
            if(f[0]=="MAGSTART"){generation=0;Dispatch(0xf7c8,false);return true;}
            if(f[0]=="MAGMATERIALIZED"){Dispatch(0xf7b1,false,"action",0xa1);return true;}
            if(f[0]!="MAGROSTER")return false;
            if(f.Length<6||(f.Length-6)%3!=0)return true;
            CoreManager.Current.CharacterFilter.LoadRoster(f,6,3);
            var rows=new MessageStruct[(f.Length-6)/3];
            for(int i=0;i<rows.Length;i++)
            {
                var row=rows[i]=new MessageStruct();
                row.Fields["character"]=Int32.Parse(f[6+i*3]);row.Fields["name"]=Decode(f[7+i*3]);
                row.Fields["deleteTimeout"]=Int32.Parse(f[8+i*3]);
            }
            ids=rows.OrderBy(r=>r.Value<string>("name"),StringComparer.Ordinal).Select(r=>r.Value<int>("deleteTimeout")==0?r.Value<int>("character"):0).ToArray();
            generation=Int32.Parse(f[1]);
            Dispatch(0xf658,true,"zonename",Decode(f[4]),"slotCount",Int32.Parse(f[3]),"characters",new MessageStruct{Rows=rows});
            Dispatch(0xf7e1,true,"server",Decode(f[5]));
            if(f[2]=="1")Dispatch(0xf7ea,true);
            return true;
        }
    }
}
