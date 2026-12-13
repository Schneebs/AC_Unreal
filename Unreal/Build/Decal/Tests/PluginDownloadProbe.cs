using System;
using System.IO;
using System.Net;
using System.Reflection;
using System.Text;
using System.Threading;

[assembly:System.Runtime.Versioning.TargetFramework(".NETFramework,Version=v4.8")]

class PluginDownloadProbe
{
    class Offline : IWebRequestCreate
    {
        public WebRequest Create(Uri uri){throw new WebException("Offline test: "+uri.Host);}
    }
    static void Check(bool condition,string message){if(!condition)throw new Exception(message);}
    static int Main(string[] args)
    {
        try
        {
            var host=Assembly.LoadFrom(Path.GetFullPath(args[0]));
            var downloads=host.GetType("Legacy.PluginDownloads",true);
            var prepare=downloads.GetMethod("Prepare",BindingFlags.Static|BindingFlags.NonPublic);
            var create=downloads.GetMethod("CreateTankRequest");
            var version=(HttpWebRequest)create.Invoke(null,new object[]{"http://auth.virindi.net/plugins/latest.php"});
            var db=(HttpWebRequest)create.Invoke(null,new object[]{"http://auth.virindi.net/plugins/gamedb/get2.php?date=123&dbver=4"});
            Check(version.Timeout==5000&&db.ReadWriteTimeout==5000,"Update checks are not bounded.");
            var other=(HttpWebRequest)create.Invoke(null,new object[]{"http://example.com/custom"});
            Check(other.Timeout==100000,"Unrelated plugin request changed.");
            string profile=Path.GetFullPath(args[2]);
            string cache=Path.Combine(profile,".cache");
            Directory.CreateDirectory(cache);
            string name=(string)downloads.GetField("MapArchiveName",BindingFlags.Static|BindingFlags.NonPublic).GetRawConstantValue();
            string archive=Path.Combine(cache,name);
            if(args[1]!="--live")
            {
                File.Copy(args[1],archive);
                WebRequest.RegisterPrefix("https://",new Offline());
            }
            WebRequest.RegisterPrefix("http://",new Offline());
            prepare.Invoke(null,new object[]{"GoArrow",profile});
            byte[] list=null;Exception failure=null;bool canceled=false;
            using(var done=new ManualResetEvent(false))
            using(var client=new WebClient())
            {
                client.DownloadDataCompleted+=(s,e)=>{failure=e.Error;canceled=e.Cancelled;if(failure==null&&!canceled)list=e.Result;done.Set();};
                client.DownloadDataAsync(new Uri("http://ac.lastalias.com/maps/dungeon_ids.csv"));
                Check(done.WaitOne(55000),"Map archive request did not complete.");
            }
            if(failure!=null)throw failure;
            Check(!canceled&&Encoding.ASCII.GetString(list).Contains("0007;Town Network;"),"Original map index is missing.");
            WebRequest.RegisterPrefix("https://",new Offline());
            using(var client=new WebClient())
            {
                byte[] map=client.DownloadData("https://ac.lastalias.com/maps/0001.gif");
                Check(Encoding.ASCII.GetString(map,0,3)=="GIF"&&map.Length>1000,"Map did not load from the cached archive offline.");
                File.WriteAllBytes(Path.Combine(profile,"0001.gif"),map);
                try{client.DownloadData("http://ac.lastalias.com/maps/other.txt");throw new Exception("Unexpected map accepted.");}
                catch(WebException){}
                try{client.DownloadData("http://ac.lastalias.com/maps/FFFF.gif");throw new Exception("Missing map fabricated.");}
                catch(WebException){}
            }
            var request=WebRequest.Create("http://ac.lastalias.com/maps/0001.gif");
            request.Abort();
            try{request.GetResponse();throw new Exception("Canceled map request completed.");}
            catch(WebException e){Check(e.Status==WebExceptionStatus.RequestCanceled,"Cancellation status lost.");}
            var valid=downloads.GetMethod("ValidArchive",BindingFlags.Static|BindingFlags.NonPublic);
            Check((bool)valid.Invoke(null,new object[]{archive}),"Downloaded/cached archive hash invalid.");
            string corrupt=Path.Combine(cache,"corrupt.zip");
            File.WriteAllText(corrupt,"not the published maps");
            Check(!(bool)valid.Invoke(null,new object[]{corrupt}),"Corrupt archive accepted.");
            // Exercise a failed restoration through WebClient, not only the hash helper.
            downloads.GetField("verifiedArchive",BindingFlags.Static|BindingFlags.NonPublic).SetValue(null,null);
            File.WriteAllText(archive,"corrupt cached download");
            using(var client=new WebClient())
                try{client.DownloadData("http://ac.lastalias.com/maps/0001.gif");throw new Exception("Corrupt offline maps accepted.");}
                catch(WebException){}
            Check(Directory.GetFiles(cache,"*.tmp").Length==0,"Failed restore left partial files.");
            Console.WriteLine("PASS: real WebClient async index, offline GIF, cancellation, missing resource, integrity and failure cleanup; bounded vTank updates.");
            return 0;
        }
        catch(Exception e){Console.Error.WriteLine(e);return 1;}
    }
}
