// Binary surface for the supported Decal.Adapter events. No Decal binaries or
// COM objects are installed, copied, or loaded by the game.
using System;
using System.Reflection;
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
        public BaseEventAttribute(string eventName) : this(eventName, null) { }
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
        internal void Start(string directory)
        {
            Path = directory;
            if (GetType().IsDefined(typeof(WireUpBaseEventsAttribute), true))
            {
                foreach (var method in GetType().GetMethods(BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance))
                foreach (BaseEventAttribute binding in method.GetCustomAttributes(typeof(BaseEventAttribute), true))
                {
                    object source = Core;
                    if (binding.FilterName == "CharacterFilter") source = Core.CharacterFilter;
                    else if (binding.FilterName == "WorldFilter") source = Core.WorldFilter;
                    else if (binding.FilterName == "EchoFilter" || (String.IsNullOrEmpty(binding.FilterName) &&
                        (binding.EventName=="ServerDispatch" || binding.EventName=="ClientDispatch"))) source=Core.EchoFilter;
                    else if (!String.IsNullOrEmpty(binding.FilterName) && binding.FilterName != "Core")
                        throw new NotSupportedException("Unsupported filter " + binding.FilterName);
                    var evt = source.GetType().GetEvent(binding.EventName);
                    if (evt == null) throw new NotSupportedException("Unsupported event " + binding.EventName);
                    evt.AddEventHandler(source, Delegate.CreateDelegate(evt.EventHandlerType, this, method));
                }
            }
            Startup();
        }
        internal void Stop() { Shutdown(); }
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

        internal void Initialized()
        {
            if (PluginInitComplete != null) PluginInitComplete(this, EventArgs.Empty);
        }

        internal bool Chat(string text, int color, int target=0)
        {
            var args=new ChatTextInterceptEventArgs { Text=text,Color=color,Target=target };
            ChatBoxMessage?.Invoke(this,args);
            if(!args.Eat)VirindiViewService.Controls.HudChatbox.Receive(text,color,GameChatClass(color));
            return args.Eat;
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
    public class LogoffEventArgs : EventArgs { public LogoffEventType Type { get { return LogoffEventType.Authorized; } } }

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
            if (Login != null) Login(this, new LoginEventArgs { Id = id });
        }

        internal bool InWorld {get;private set;}
        internal void Complete()
        {
            InWorld=true;
            if (LoginComplete != null) LoginComplete(this, EventArgs.Empty);
        }

        internal void Leave()
        {
            if (Id == 0) return;
            InWorld=false;
            CoreManager.Current.IDQueue.ClearAll();
            if (Logoff != null) Logoff(this, new LogoffEventArgs());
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
