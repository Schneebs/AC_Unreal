using System;
using Decal.Adapter;

namespace Decal.Interop.Filters
{
    public delegate void IEchoSink2_EchoServerEventHandler(Net.IMessage2 message);
    public delegate void IEchoSink2_EchoClientEventHandler(Net.IMessage2 message);
    public interface IEchoSink2_Event
    {
        event IEchoSink2_EchoServerEventHandler EchoServer;
        event IEchoSink2_EchoClientEventHandler EchoClient;
    }
    public interface IEcho2 {}
    public interface EchoFilter2 : IEcho2,IEchoSink2_Event {}
}

namespace Decal.Interop.Net
{
    public interface IMessage
    {
        int Type {get;}
        byte[] RawData {get;}
        object get_Value(object key);
        IMessageMember get_Struct(object key);
        byte[] get_RawValue(object key);
        string get_FieldName(int index);
        int Count {get;}
    }
    // The Decal PIA repeats the base slots on IMessage2. Older compilers emit
    // member references against both interfaces, including the indexed getters.
    public interface IMessage2 : IMessage
    {
        new int Type {get;}
        new byte[] RawData {get;}
        new object get_Value(object key);
        new IMessageMember get_Struct(object key);
        new byte[] get_RawValue(object key);
        new string get_FieldName(int index);
        new int Count {get;}
        MessageRoot Begin {get;}
    }
    public interface IMessageMember
    {
        object get_Value(object key);
        byte[] get_RawValue(object key);
        IMessageMember get_Struct(object key);
        string get_FieldName(int index);
        int Count {get;}
        int BeginOffset {get;}
        int EndOffset {get;}
    }
    public interface IMessageIterator
    {
        object get_Next(object key);
        object Current {get;}
        string FieldName {get;}
        int Index {get;}
        string get_NextString(string name);
        int get_NextInt(string name);
        double get_NextFloat(string name);
        MessageRoot get_NextObject(string name);
        MessageRoot NextObjectIndex {get;}
        IMessage Message {get;}
        void Reset();
        ulong get_NextQWord(string name);
    }
    public interface MessageRoot : IMessageIterator {}

    // Share the existing decoded packet, including its original scalar types
    // and byte ranges. Every Begin/Struct access allocates an independent cursor.
    internal abstract class FieldsView
    {
        protected readonly MessageStruct data;
        protected FieldsView(MessageStruct data){this.data=data;}
        protected abstract IMessage Packet {get;}
        protected int Position(object key)=>key is string name ? data.Index(name) : key==null ? -1 : Convert.ToInt32(key);
        public int Count=>data.Count;
        public string get_FieldName(int index)=>data.Name(index);
        public byte[] get_RawValue(object key)=>data.RawValue(Position(key));
        public object get_Value(object key)
        {
            var value=data[Position(key)];
            return value is MessageStruct child ? new Member(Packet,child) : value;
        }
        public IMessageMember get_Struct(object key)=>get_Value(key) as IMessageMember;
    }

    internal sealed class Envelope : FieldsView,IMessage2
    {
        internal Envelope(Message message):base(message){}
        protected override IMessage Packet=>this;
        public int Type=>((Message)data).Type;
        public byte[] RawData=>data.RawData;
        public MessageRoot Begin=>new Member(this,data);
    }

    internal sealed class Member : FieldsView,IMessageMember,MessageRoot
    {
        internal Member(IMessage packet,MessageStruct value):base(value){Message=packet;}
        public IMessage Message {get;}
        protected override IMessage Packet=>Message;
        public int BeginOffset=>data.Wire.Offset;
        public int EndOffset=>BeginOffset+data.Wire.Count;
        public int Index {get;private set;}=-1;
        public object Current {get;private set;}
        string IMessageIterator.FieldName=>data.Name(Index);
        public void Reset(){Index=-1;Current=null;}
        public object get_Next(object key)
        {
            int next=Index+1;
            if(key is string name)
            {
                while(next<Count && !String.Equals(data.Name(next),name,StringComparison.OrdinalIgnoreCase))next++;
            }
            else if(key!=null)next=Position(key);
            if(next<0 || next>=Count)return null;
            Index=next;
            return Current=get_Value(next);
        }
        public string get_NextString(string name)=>get_Next(name) as string;
        public int get_NextInt(string name)=>Convert.ToInt32(get_Next(name));
        public double get_NextFloat(string name)=>Convert.ToDouble(get_Next(name));
        // The managed decoder keeps QWORDs in signed longs. The PIA returns
        // those same bits unsigned, including values with the high bit set.
        public ulong get_NextQWord(string name)=>unchecked((ulong)Convert.ToInt64(get_Next(name)));
        public MessageRoot get_NextObject(string name)=>get_Next(name) as MessageRoot;
        public MessageRoot NextObjectIndex=>get_Next(null) as MessageRoot;
    }
}
