extern alias Retail;
extern alias Unreal;
using System;
using System.IO;
using System.Linq;
using System.Reflection;
using System.Xml.Linq;
using RetailMessage = Retail::Decal.Adapter.Message;
using UnrealMessage = Unreal::Decal.Adapter.Message;

// Run both parsers in an offline x86 process against the same installed Decal dictionary.
internal static class MessageParity
{
    const BindingFlags PrivateStatic=BindingFlags.Static|BindingFlags.NonPublic;
    static readonly MethodInfo GetParser=typeof(RetailMessage).GetMethod("GetParser",PrivateStatic);
    static readonly MethodInfo Read=typeof(UnrealMessage).Assembly.GetType("MessageWire").GetMethod("Read",PrivateStatic);
    static string sample;
    static int comparisons,fields;

    static void Require(bool ok,string what)
    {
        if(!ok)throw new InvalidDataException(sample+" / "+what);
    }

    static void CheckCoordinates()
    {
        sample="coordinates";
        var retail=new Retail::Decal.Adapter.Wrappers.CoordsObject(-1.25,2.5);
        var unreal=new Unreal::Decal.Adapter.Wrappers.CoordsObject(-1.25,2.5);
        foreach(int ns in new[]{-1,0,1})
        foreach(int ew in new[]{-1,0,1})
        {
            var r=new Retail::Decal.Adapter.Wrappers.CoordsObject(retail.NorthSouth+ns,retail.EastWest+ew);
            var u=new Unreal::Decal.Adapter.Wrappers.CoordsObject(unreal.NorthSouth+ns,unreal.EastWest+ew);
            var expectedDegrees=retail.AngleToCoords(r);
            var actualDegrees=unreal.AngleToCoords(u);
            var expectedRadians=retail.AngleToCoordsRadians(r);
            var actualRadians=unreal.AngleToCoordsRadians(u);
            Require(Math.Abs(expectedDegrees-actualDegrees)<1e-12 && Math.Abs(expectedRadians-actualRadians)<1e-14,
                String.Format("bearing at ({0},{1}), degrees {2:R}/{3:R}, radians {4:R}/{5:R}",
                              ns,ew,expectedDegrees,actualDegrees,expectedRadians,actualRadians));
            Require(retail.DistanceToCoords(r)==unreal.DistanceToCoords(u) && retail.Equals(r)==unreal.Equals(u),"distance/equality");
        }
        Require(retail.ToString()==unreal.ToString() && retail.ToString("0.000")==unreal.ToString("0.000"),"coordinate formatting");
        var rv=new Retail::Decal.Adapter.Wrappers.Vector3Object(1.5,-2,3);
        var uv=new Unreal::Decal.Adapter.Wrappers.Vector3Object(1.5,-2,3);
        Require(rv.ToString()==uv.ToString() && rv.Equals(null)==uv.Equals(null),"vector formatting/equality");
        Console.WriteLine("Matched the retail coordinate and bearing APIs in all eight directions and at zero distance.");
    }

    static void Compare(Retail::Decal.Adapter.MessageStruct expected,Unreal::Decal.Adapter.MessageStruct actual)
    {
        Require(expected.Count==actual.Count,"field count "+expected.Count+" vs "+actual.Count);
        for(int i=0;i<expected.Count;i++)
        {
            string name=expected.Name(i);
            Require(name==actual.Name(i) && actual.Name(name.ToUpperInvariant())==name,"field name "+name);
            Require(expected.RawValue(i).SequenceEqual(actual.RawValue(i)),"raw field "+name);
            Require(expected.RawValue(name).SequenceEqual(actual.RawValue(name)),"named raw field "+name);
            fields++;
            var child=expected.Struct(i);
            if(child==null)Require(Object.Equals(expected[i],actual[i]) && Object.Equals(expected[name],actual[name]),"value "+name);
            else
            {
                var other=actual.Struct(i);
                Require(other!=null && other.Parent!=null && other.RawData.SequenceEqual(child.RawData),"child "+name);
                Require(Object.ReferenceEquals(other.Next,actual[i+1]),"next sibling "+name);
                Compare(child,other);
            }
        }
        Require(actual[-1]==null && actual.RawValue(actual.Count)==null && actual.Name("missing field")==null,"missing field");
    }

    static void Check(byte[] bytes,bool inbound,string variant)
    {
        int opcode=BitConverter.ToInt32(bytes,0);
        sample=opcode.ToString("X4")+" "+(inbound?"in ":"out ")+variant;
        object parser=GetParser.Invoke(null,new object[]{opcode,inbound?Retail::Decal.Adapter.MessageDirection.Inbound:Retail::Decal.Adapter.MessageDirection.Outbound});
        var expected=(RetailMessage)Activator.CreateInstance(typeof(RetailMessage),BindingFlags.Instance|BindingFlags.NonPublic,null,new object[]{bytes,parser},null);
        var actual=(UnrealMessage)Read.Invoke(null,new object[]{bytes,inbound});
        var reflectiveParser=typeof(UnrealMessage).GetMethod("GetParser",PrivateStatic).Invoke(null,new object[]{
            opcode,inbound?Unreal::Decal.Adapter.MessageDirection.Inbound:Unreal::Decal.Adapter.MessageDirection.Outbound});
        var replay=(UnrealMessage)Activator.CreateInstance(typeof(UnrealMessage),BindingFlags.Instance|BindingFlags.NonPublic,null,new object[]{bytes,reflectiveParser},null);
        Require(actual.Type==replay.Type && actual.Count==replay.Count && replay.RawData.SequenceEqual(bytes),"reflective message replay");
        Require(expected.Type==actual.Type && expected.RawData.SequenceEqual(actual.RawData),"full payload");
        Compare(expected,actual);
        comparisons++;
    }

    static void Store(byte[] bytes,int offset,int value){Buffer.BlockCopy(BitConverter.GetBytes(value),0,bytes,offset,4);}
    static int Main(string[] args)
    {
        typeof(RetailMessage).GetMethod("Initialize",PrivateStatic).Invoke(null,new object[]{args[0]});
        var messages=XDocument.Load(args[0]).Root.Element("messages").Elements().ToArray();
        foreach(var schema in messages)
        {
            int opcode=Convert.ToInt32((string)schema.Attribute("type"),16);
            var bytes=new byte[2048];Store(bytes,0,opcode);
            if(opcode==0xf7e2)Store(bytes,29,8); // The transfer size includes a four- or eight-byte prefix.
            Check(bytes,true,"zero fields");
            Check(bytes,false,"zero fields");
            if(opcode!=0xf7b0 && opcode!=0xf7b1)continue;
            bool inbound=opcode==0xf7b0;
            foreach(var branch in schema.Element("switch").Elements("case"))
            {
                int code=Convert.ToInt32((string)branch.Attribute("value"),16);
                Store(bytes,inbound?12:8,code);
                Check(bytes,inbound,"branch "+code.ToString("X"));
            }
        }
        // An observed fellowship dismissal, a non-ASCII extended-length string and an unknown opcode.
        Check(new byte[]{0xb0,0xf7,0,0,43,0,0,0,1,0,0,0,0xa4,0,0,0,44,0,0,0},true,"dismiss fellow");
        Check(new byte[]{0x9e,1,0,0,255,255,2,0,0,0,0xe9,33,44,0,0,0,45,0,0,0},true,"long string prefix");
        Check(new byte[]{0xab,0xcd,0xab,0,1,2,3,4,5},false,"extension");
        // Two nested resource vectors, each with populated rows, exercise numeric row names and ancestor lookup.
        int[] revision={0xf7e7,48,1,11,22,33,2,101,102,2,201,202};
        Check(revision.SelectMany(BitConverter.GetBytes).ToArray(),true,"revision resource lists");
        // Compare the retail dictionary's field names and flag values when only
        // one identifier table is present. Setting both flags conceals a swap.
        foreach(int mask in new[]{0x08,0x40,0x48})
        {
            using(var buffer=new MemoryStream())
            using(var writer=new BinaryWriter(buffer))
            {
                writer.Write(0xf7b0);writer.Write(43);writer.Write(1);writer.Write(0x13);
                writer.Write(mask);writer.Write(1);
                foreach(int bit in new[]{0x08,0x40})
                {
                    if((mask&bit)==0)continue;
                    writer.Write((short)1);writer.Write((short)16);
                    writer.Write(bit);writer.Write(bit==8?0x06000123:0x50000456);
                }
                // Remaining empty vector/options headers, followed by empty inventory.
                writer.Write(new byte[64]);
                Check(buffer.ToArray(),true,"login with identifier flags "+mask.ToString("X2"));
            }
        }
        CheckCoordinates();
        Console.WriteLine("Compared {0} payload/direction cases across {1} installed schemas and {2} fields with the retail Decal.Adapter.dll.",comparisons,messages.Length,fields);
        return 0;
    }
}
