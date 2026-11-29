using System;
using System.IO;
using System.Text;
using UBManager;
internal class Program {
    static int Main(string[] args) {
        if(args.Length!=4) return 2;
        try {
            File.WriteAllLines(args[3], GearCheck.Compare(args[0],args[1],args[2]),new UTF8Encoding(false));
            return 0;
        } catch(Exception ex) {
            Console.Error.WriteLine(ex.Message);
            return 1;
        }
    }
}
