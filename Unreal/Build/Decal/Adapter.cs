// Binary surface for the supported Decal.Adapter events. No Decal binaries or
// COM objects are installed, copied, or loaded by the game.
using System;
using System.Collections.Generic;
using System.Reflection;
using System.Runtime.CompilerServices;
using Decal.Adapter.Wrappers;

namespace Decal.Adapter
{
    [AttributeUsage(AttributeTargets.Class)]
    public sealed class WireUpBaseEventsAttribute : Attribute { }

    [AttributeUsage(AttributeTargets.Method, AllowMultiple = true)]
    public sealed class BaseEventAttribute : Attribute
    {
        public string EventName { get; private set; }
        public string FilterName { get; private set; }
        public BaseEventAttribute(string eventName) : this(eventName, string.Empty) { }
        public BaseEventAttribute(string eventName, string baseFilter)
        {
            EventName = eventName;
            FilterName = baseFilter;
        }
    }

    public sealed class FriendlyNameAttribute : Attribute
    {
        public string Name { get; private set; }
        public FriendlyNameAttribute(string name) { Name = name; }
    }

    public class EatableEventArgs : EventArgs
    {
        public bool Eat { get; set; }
    }

    internal static class RetailEvent
    {
        // Delegates are immutable. Keep the ordered list for frequent frame and packet hooks.
        static readonly ConditionalWeakTable<Delegate,Delegate[]> subscribers=new ConditionalWeakTable<Delegate,Delegate[]>();
        internal static Delegate[] List(Delegate callback)=>subscribers.GetValue(callback,d=>d.GetInvocationList());

        internal static void Fire(this EventHandler callback,object sender,EventArgs args)
        {
            foreach(EventHandler handler in List(callback))
                try{handler(sender,args);}catch(Exception error){Report(error);}
        }
        internal static void Fire<T>(this EventHandler<T> callback,object sender,T args) where T:EventArgs
        {
            foreach(EventHandler<T> handler in List(callback))
                try{handler(sender,args);}catch(Exception error){Report(error);}
        }
        internal static bool Intercept<T>(this EventHandler<T> callback,object sender,T args) where T:EatableEventArgs
        {
            bool eaten=args.Eat;
            if(callback!=null)
                foreach(EventHandler<T> handler in List(callback))
                    try{handler(sender,args);eaten|=args.Eat;}catch(Exception error){Report(error);}
            return eaten;
        }
        internal static void Report(Exception error){System.Diagnostics.Trace.TraceError("Decal event handler: {0}",error);}
    }

    public class ChatTextInterceptEventArgs : EatableEventArgs
    {
        public string Text { get; internal set; }
        public int Color { get; internal set; }
        public int Target { get; internal set; }
    }

    public abstract partial class Extension : MarshalByRefObject
    {
        public string Path { get; internal set; }
        public virtual string ReferenceName { get { return GetType().FullName; } }
        protected CoreManager Core { get { return CoreManager.Current; } }
        protected event EventHandler<ChatTextInterceptEventArgs> ChatBoxMessage
        {
            add { Core.ChatBoxMessage += value; }
            remove { Core.ChatBoxMessage -= value; }
        }
        protected virtual void Startup() {}
        protected virtual void Shutdown() {}
        readonly List<Action> disconnect=new List<Action>();
        internal void Start(string directory)
        {
            Path = directory;
            try
            {
                if(GetType().IsDefined(typeof(WireUpBaseEventsAttribute),true))WireBaseEvents();
                if(this is PluginBase plugin)ClassicViews.Bind(plugin);
                Startup();
            }
            catch{Unwire();throw;}
        }
        void WireBaseEvents()
        {
            const BindingFlags flags=BindingFlags.Public|BindingFlags.NonPublic|BindingFlags.Instance;
            foreach(var method in GetType().GetMethods(flags))
            foreach(BaseEventAttribute binding in method.GetCustomAttributes(typeof(BaseEventAttribute),true))
            {
                object source=this;
                if(!String.IsNullOrEmpty(binding.FilterName))
                    source=binding.FilterName=="Core"?Core:Core.GetType().GetProperty(binding.FilterName)?.GetValue(Core);
                var evt=source?.GetType().GetEvent(binding.EventName,flags);
                if(evt==null && source==this)
                {
                    source=Core;
                    evt=Core.GetType().GetEvent(binding.EventName,flags);
                }
                if(evt==null)continue;
                var parameters=new object[]{Delegate.CreateDelegate(evt.EventHandlerType,this,method)};
                evt.GetAddMethod(true).Invoke(source,parameters);
                disconnect.Add(()=>evt.GetRemoveMethod(true).Invoke(source,parameters));
            }
        }
        void Unwire()
        {
            foreach(var remove in disconnect)
                try{remove();}catch(Exception error){RetailEvent.Report(error);}
            disconnect.Clear();
            if(this is PluginBase plugin)plugin.CloseViews();
        }
        internal void Stop(){try{Shutdown();}finally{Unwire();}}
    }

    public abstract partial class PluginBase : Extension
    {
        protected PluginHost Host { get; private set; }
        protected PluginBase() { Host = new PluginHost(); }
        public virtual BindingFlags BindingFlags
        {
            get { return BindingFlags.Instance | BindingFlags.Public | BindingFlags.NonPublic; }
        }
    }

    public partial class CoreManager : MarshalByRefObject
    {
        private static readonly CoreManager Instance = new CoreManager();
        public static CoreManager Current { get { return Instance; } }
        public CharacterFilter CharacterFilter { get; private set; }
        public HooksWrapper Actions { get; private set; }
        public event EventHandler<EventArgs> PluginInitComplete;
        public event EventHandler<ChatTextInterceptEventArgs> ChatBoxMessage;
        internal bool HasChatListeners => ChatBoxMessage!=null;

        private CoreManager()
        {
            CharacterFilter = new CharacterFilter();
            Actions = new HooksWrapper();
        }

        internal bool Chat(string text, int color, int target=0)
        {
            var args=new ChatTextInterceptEventArgs { Text=text,Color=color,Target=target };
            bool eaten=ChatBoxMessage.Intercept(this,args);
            if(!eaten)VirindiViewService.Controls.HudChatbox.Receive(text,color,GameChatClass(color));
            return eaten;
        }
        static VirindiViewService.eConsoleColorClass GameChatClass(int color)
        {
            // Retail console color classes; channel filters operate on the class,
            // while the received AC color remains available for presentation.
            switch(color)
            {
                case 0:case 1:case 16:case 20:case 23:case 24:case 25:return VirindiViewService.eConsoleColorClass.SystemMessage;
                case 7:case 17:return VirindiViewService.eConsoleColorClass.Magic;
                case 8:case 9:case 22:return VirindiViewService.eConsoleColorClass.MyMeleeAttack;
                case 6:case 15:case 21:return VirindiViewService.eConsoleColorClass.OtherMeleeAttack;
                case 4:case 11:return VirindiViewService.eConsoleColorClass.MyTell;
                case 3:case 10:case 19:return VirindiViewService.eConsoleColorClass.OtherTell;
                case 14:case 27:case 28:case 29:return VirindiViewService.eConsoleColorClass.GlobalChat;
                case 18:return VirindiViewService.eConsoleColorClass.AllegianceChat;
                case 2:return VirindiViewService.eConsoleColorClass.OpenChat;
                case 12:return VirindiViewService.eConsoleColorClass.OpenEmote;
                case 13:return VirindiViewService.eConsoleColorClass.StatRaised;
                case 5:return VirindiViewService.eConsoleColorClass.RareFound;
                case 26:return VirindiViewService.eConsoleColorClass.StatusError;
                case 99:return VirindiViewService.eConsoleColorClass.Link;
                default:return VirindiViewService.eConsoleColorClass.Unknown;
            }
        }
    }
}

namespace Decal.Adapter.Wrappers
{
    public class LoginEventArgs : EventArgs { public int Id { get; internal set; } }
    public class LogoffEventArgs : EventArgs { public LogoffEventType Type {get;internal set;}=LogoffEventType.Authorized; }

    public partial class CharacterFilter : GenericDisposableWrapper<Decal.Interop.Filters.CharacterStats>
    {
        public int Id { get; private set; }
        public string Name { get; private set; }
        public string Server { get; private set; }
        public event EventHandler LoginComplete;
        public event EventHandler<LoginEventArgs> Login;
        public event EventHandler<LogoffEventArgs> Logoff;

        internal void Enter(int id, string name, string server)
        {
            Begin(id,name,server);
            Complete();
        }

        internal void Begin(int id, string name, string server)
        {
            Leave();
            Id = id;
            Name = name;
            Server = server;
            Login?.Fire(this, new LoginEventArgs { Id = id });
        }

        internal bool InWorld {get;private set;}
        internal void RequestLogoff()
        {
            if(InWorld)Logoff?.Fire(this,new LogoffEventArgs {Type=LogoffEventType.Requested});
        }
        internal void Complete()
        {
            InWorld=true;
            LoginComplete?.Fire(this, EventArgs.Empty);
        }

        internal void Leave()
        {
            if (Id == 0) return;
            InWorld=false;
            CoreManager.Current.IDQueue.Stop();
            Logoff?.Fire(this, new LogoffEventArgs());
            Id = 0;
            XPToNextLevel = 0;totalXP=unassignedXP=null;shortcuts=null;ClassTemplate="";
            Age = 0;
            Rank = CharacterOptionFlags = 0;
            Luminance=null;
            Name = Server = "";
            Known.Clear();
            Enchantments.Values.Clear();
            Skills.Values.Clear();
            ResetDetails();
            Underlying.Skills.Clear();
            CoreManager.Current.WorldFilter.Objects.Clear();
            CoreManager.Current.WorldFilter.OpenVendor=null;ServerPopulation=0;
            CoreManager.Current.Actions.Reset();
        }
    }

    public class HostBase : MarshalByRefObject { }
    public partial class PluginHost : HostBase
    {
        public HooksWrapper Actions { get { return CoreManager.Current.Actions; } }
    }

    public partial class HooksWrapper : MarshalByRefObject
    {
        public void AddChatText(string text, int color) { DecalHost.DisplayChat(text,color,0); }
        public void AddChatText(string text, int color, int target) { DecalHost.DisplayChat(text,color,target); }
        public void AddChatTextRaw(string text, int color) { DecalHost.DisplayChat(text,color,0); }
        public void AddChatTextRaw(string text, int color, int target) { DecalHost.DisplayChat(text,color,target); }
    }
}
