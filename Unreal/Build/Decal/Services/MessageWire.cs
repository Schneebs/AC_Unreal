using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Text;
using System.Xml.Linq;
using Decal.Adapter;
using Decal.Adapter.NetParser;

namespace Decal.Adapter.NetParser
{
    // Legacy plugins obtain the parser and byte-array constructor by reflection.
    internal sealed class MemberParser
    {
        internal readonly XElement Schema;
        internal MemberParser(XElement schema){Schema=schema;}
    }
}

// Decal's protocol dictionary describes fields at game-message boundaries.
// Keep the bytes even for unknown opcodes and newer server extensions.
internal sealed class MessageWire
{
    static readonly Dictionary<int,XElement> messages;
    static readonly Dictionary<int,MemberParser> parsers;
    static readonly Dictionary<string,XElement> types;
    static readonly Encoding ansi=Encoding.GetEncoding(1252);
    static MessageWire()
    {
        using(var stream=typeof(MessageWire).Assembly.GetManifestResourceStream("DecalMessages.xml"))
        {
            var schema=XDocument.Load(stream).Root;
            messages=schema.Element("messages").Elements().ToDictionary(e=>Convert.ToInt32((string)e.Attribute("type"),16));
            parsers=messages.ToDictionary(entry=>entry.Key,entry=>new MemberParser(entry.Value));
            types=schema.Element("datatypes").Elements().ToDictionary(e=>(string)e.Attribute("name"));
        }
    }
    readonly MemoryStream stream;
    readonly BinaryReader input;
    readonly BinaryWriter output;
    readonly byte[] source;
    readonly List<Tuple<MessageStruct,int,int>> written;
    int rows;
    MessageWire(byte[] bytes)
    {
        source=bytes;
        stream=bytes==null?new MemoryStream():new MemoryStream(bytes,false);
        if(bytes==null){output=new BinaryWriter(stream);written=new List<Tuple<MessageStruct,int,int>>();}
        else input=new BinaryReader(stream);
    }
    static uint Bits(object value)
    {
        if(value is short word)return unchecked((ushort)word);
        return unchecked((uint)Convert.ToInt64(value,CultureInfo.InvariantCulture));
    }
    static uint Mask(XElement node,string attribute){return Convert.ToUInt32((string)node.Attribute(attribute),16);}
    static int Pad(int length){return (4-(length&3))&3;}
    byte[] Bytes(int count)
    {
        if(count<0 || count>stream.Length-stream.Position)throw new EndOfStreamException();
        return input.ReadBytes(count);
    }
    object ReadValue(string type)
    {
        switch(type)
        {
            case "BYTE":return input.ReadByte();
            case "WORD":return input.ReadInt16();
            case "DWORD":return input.ReadInt32();
            case "QWORD":return input.ReadInt64();
            case "float":return input.ReadSingle();
            case "double":return input.ReadDouble();
            case "PackedDWORD":
                int hi=input.ReadUInt16();
                return hi<0x8000?hi:((hi&0x7fff)<<16)|input.ReadUInt16();
            case "String":
                int n=input.ReadInt16();
                if(n==-1)n=input.ReadInt32();
                string text=ansi.GetString(Bytes(n));Bytes(Pad((int)stream.Position));return text;
            case "WString":
            case "PackedWORD":
                int length=input.ReadByte();
                if(length>=128)length=((length&127)<<8)|input.ReadByte();
                if(type=="PackedWORD")return length;
                return Encoding.Unicode.GetString(Bytes(length*2));
            default:throw new InvalidDataException("Unknown Decal primitive "+type);
        }
    }
    // The SDK exposes the decoded wire type for both live and reconstructed messages.
    object WriteValue(string type,object value)
    {
        switch(type)
        {
            case "BYTE":var b=unchecked((byte)Bits(value));output.Write(b);return b;
            case "WORD":var word=unchecked((short)Bits(value));output.Write(word);return word;
            case "DWORD":var dword=unchecked((int)Bits(value));output.Write(dword);return dword;
            case "QWORD":var qword=Convert.ToInt64(value);output.Write(qword);return qword;
            case "float":var single=Convert.ToSingle(value);output.Write(single);return single;
            case "double":var number=Convert.ToDouble(value);output.Write(number);return number;
            case "PackedDWORD":
                uint id=Bits(value);
                if(id>=0x8000)output.Write((ushort)(0x8000|(id>>16)));
                output.Write((ushort)id);return (int)(id&0x7fffffff);
            case "String":
                var bytes=ansi.GetBytes((string)value??"");
                if(bytes.Length>short.MaxValue){output.Write((short)-1);output.Write(bytes.Length);}
                else output.Write((short)bytes.Length);
                output.Write(bytes);output.Write(new byte[Pad((int)stream.Position)]);return (string)value??"";
            case "WString":
            case "PackedWORD":
                string text=value as string??"";
                int length=type=="WString"?text.Length:Convert.ToInt32(value);
                if(length>=128)output.Write((byte)(128|(length>>8)));
                output.Write((byte)length);
                if(type=="WString"){output.Write(Encoding.Unicode.GetBytes(text));return text;}
                return length;
            default:throw new InvalidDataException("Unknown Decal primitive "+type);
        }
    }
    static object RelativeField(MessageStruct data,string name)
    {
        for(var parent=data;parent!=null;parent=parent.Parent)
            if(parent[name]!=null)return parent[name];
        return null;
    }
    void BindChild(MessageStruct child,MessageStruct parent,int index)
    {
        child.Parent=parent;
        child.ParentIndex=index;
    }
    void Visit(XElement schema,MessageStruct data)
    {
        foreach(var node in schema.Elements())
        {
            string name=(string)node.Attribute("name");
            int fieldStart=(int)stream.Position;
            switch(node.Name.LocalName)
            {
                case "field":
                    string type=(string)node.Attribute("type");
                    if(types.TryGetValue(type,out var def) && def.Attribute("primitive")==null)
                    {
                        var child=data.Struct(name)??new MessageStruct();
                        BindChild(child,data,data.Layout.Count);
                        data.Fields[name]=child;Structure(def,child);
                    }
                    else if(input!=null)data.Fields[name]=ReadValue(type);
                    else data.Fields[name]=WriteValue(type,data[name]);
                    break;
                case "maskmap":
                case "switch":
                    uint flags=Bits(RelativeField(data,name));
                    if(node.Attribute("xor")!=null)flags^=Mask(node,"xor");
                    foreach(var branch in node.Elements())
                    {
                        uint mask=Mask(branch,"value");
                        if(branch.Name=="mask"?(flags&mask)!=0:flags==mask)Visit(branch,data);
                    }
                    break;
                case "align":
                    int padding=Pad((int)stream.Position);
                    if(input!=null)Bytes(padding);else output.Write(new byte[padding]);
                    if(padding!=0 && data.Layout.Count!=0)
                    {
                        int last=data.Layout.Count-1;
                        var aligned=data.Layout[last];aligned.Length+=padding;data.Layout[last]=aligned;
                    }
                    break;
                case "vector":
                    uint count=Bits(RelativeField(data,(string)node.Attribute("length")));
                    if(node.Attribute("mask")!=null)
                    {
                        uint mask=Mask(node,"mask");count&=mask;
                        while(mask!=0 && (mask&1)==0){count>>=1;mask>>=1;}
                    }
                    int skip=(int?)node.Attribute("skip")??0;
                    if(count<skip || count-skip>262144-rows)throw new InvalidDataException("Invalid vector size");
                    int size=(int)count-skip;
                    if(input!=null && size>stream.Length-stream.Position)throw new EndOfStreamException();
                    rows+=size;
                    var list=data.Struct(name)??new MessageStruct();
                    BindChild(list,data,data.Layout.Count);
                    int start=(int)stream.Position;
                    if(input!=null)list.Rows=new MessageStruct[size];
                    for(int i=0;i<size;++i)
                    {
                        var row=input!=null?(list.Rows[i]=new MessageStruct()):list.Struct(i)??new MessageStruct();
                        BindChild(row,list,i);
                        Structure(node,row);
                    }
                    Slice(list,start);data.Fields[name]=list;
                    break;
            }
            if(node.Name=="field" || node.Name=="vector")
                data.Layout.Add(new MessageStruct.Field {Name=name,Value=data[name],Start=fieldStart,Length=(int)stream.Position-fieldStart});
        }
    }
    void Slice(MessageStruct data,int start)
    {
        int length=(int)stream.Position-start;
        if(input==null)written.Add(Tuple.Create(data,start,length));
        else data.Wire=new ArraySegment<byte>(source,start,length);
    }
    void Structure(XElement def,MessageStruct data)
    {
        data.Layout=new List<MessageStruct.Field>();
        int start=(int)stream.Position;
        Visit(def,data);
        Slice(data,start);
    }
    internal static MessageStruct ReadType(string type,byte[] bytes)
    {
        var data=new MessageStruct();
        var codec=new MessageWire(bytes);
        codec.Structure(types[type],data);
        return data;
    }
    internal static Message Read(byte[] bytes,bool inbound)
    {
        return new Message(bytes,Parser(BitConverter.ToInt32(bytes,0),inbound));
    }
    internal static MemberParser Parser(int type,bool inbound)
    {
        if(!parsers.TryGetValue(type,out var parser))return null;
        var direction=(string)parser.Schema.Attribute("direction");
        return direction=="both" || inbound==(direction!="outbound") ? parser : null;
    }
    internal static void Decode(Message msg,byte[] bytes,MemberParser parser)
    {
        msg.Type=BitConverter.ToInt32(bytes,0);
        msg.Wire=new ArraySegment<byte>(bytes);
        if(parser==null)return;
        var codec=new MessageWire(bytes);
        codec.stream.Position=4;
        msg.Layout=new List<MessageStruct.Field>();
        try{codec.Visit(parser.Schema,msg);}
        catch(EndOfStreamException){} // Custom servers may end a record before the stock tail.
        catch(InvalidDataException){}
    }
    internal static void EncodeSnapshot(Message msg)
    {
        var codec=new MessageWire(null);
        codec.output.Write(msg.Type);
        msg.Layout=new List<MessageStruct.Field>();
        if(messages.TryGetValue(msg.Type,out var schema))codec.Visit(schema,msg);
        var bytes=codec.stream.ToArray();
        msg.Wire=new ArraySegment<byte>(bytes);
        foreach(var part in codec.written)part.Item1.Wire=new ArraySegment<byte>(bytes,part.Item2,part.Item3);
    }
}
