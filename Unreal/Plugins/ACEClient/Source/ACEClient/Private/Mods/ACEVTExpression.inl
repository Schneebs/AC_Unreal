// Small, bounded expression compiler. Its output is interpreted, never eval'd.
struct VTExpression
{
    const FString& Text;int At=0,Nodes=0;FString Error;
    void Space(){while(At<Text.Len()&&FChar::IsWhitespace(Text[At]))++At;}
    bool Take(const TCHAR* Token){Space();const int N=FCString::Strlen(Token);if(Text.Mid(At,N)==Token){At+=N;return true;}return false;}
    int ProgramNodes=0;
    int IndexDepth=0;
    J Node(const FString& Op)
    {
        auto O=MakeShared<FJsonObject>();O->SetStringField(TEXT("op"),Op);
        ++ProgramNodes;
        if (++Nodes>512) Error=TEXT("Expression statement exceeds 512 nodes");
        else if (ProgramNodes>1024) Error=TEXT("Expression program exceeds 1024 nodes");
        return O;
    }
    J Program()
    {
        auto First=Expr(2,0);Space();
        if(At>=Text.Len()||Text[At]!=';')return First;
        A Statements{Obj(First)};
        while(Error.IsEmpty()&&Take(TEXT(";")))
        {
            Space();if(At==Text.Len())break;
            Nodes=0;Statements.Add(Obj(Expr(2,0)));Space();
        }
        Nodes=0;auto O=Node(TEXT("sequence"));O->SetArrayField(TEXT("statements"),Statements);return O;
    }
    J Atom(int Depth)
    {
        Space();if(Depth>20||At>=Text.Len()){Error=TEXT("Invalid or excessively nested expression");return Node(TEXT("invalid"));}
        if(Take(TEXT("("))){auto O=Expr(1,Depth+1);if(!Take(TEXT(")")))Error=TEXT("Missing )");return O;}
        const bool Persistent=Take(TEXT("@"));const bool Global=!Persistent && Take(TEXT("&"));
        if(Persistent||Global||Take(TEXT("$")))
        {
            auto O=Node(TEXT("call"));auto Name=Atom(Depth+1);Space();
            if(At<Text.Len()&&Text[At]=='='&&(At+1==Text.Len()||Text[At+1]!='='))
            {
                ++At;O->SetStringField(TEXT("name"),Global?TEXT("setgvar"):Persistent?TEXT("setpvar"):TEXT("setvar"));
                O->SetArrayField(TEXT("args"),{Obj(Name),Obj(Expr(2,Depth+1))});return O;
            }
            O->SetStringField(TEXT("name"),Global?TEXT("getgvar"):Persistent?TEXT("getpvar"):TEXT("getvar"));O->SetArrayField(TEXT("args"),{Obj(Name)});return O;
        }
        if(Take(TEXT("!"))){auto O=Node(TEXT("not"));O->SetObjectField(TEXT("left"),Postfix(Depth+1));return O;}
        if(Take(TEXT("-"))){auto O=Node(TEXT("negative"));O->SetObjectField(TEXT("left"),Postfix(Depth+1));return O;}
        if(Take(TEXT("`")))
        {
            FString Literal;bool Closed=false;
            while(At<Text.Len())
            {
                if(Text[At]=='\\')
                {
                    const int32 Start=At;
                    while(At<Text.Len()&&Text[At]=='\\')++At;
                    const int32 Slashes=At-Start;
                    if(At<Text.Len()&&Text[At]=='`')
                    {
                        // Retail STRING lexes a backslash immediately before a backtick
                        // as content even after an even run. Unescape only this layer.
                        for(int32 I=0;I<Slashes/2;++I)Literal+='\\';
                        Literal+=Text[At++];continue;
                    }
                    // Retail removes the escape on any following non-newline character.
                    for(int32 I=0;I<Slashes/2;++I)Literal+='\\';
                    if(Slashes%2)
                    {
                        if(At<Text.Len()&&Text[At]!='\n')Literal+=Text[At++];
                        else Literal+='\\';
                    }
                    continue;
                }
                if(Text[At]=='`'){++At;if(At<Text.Len()&&Text[At]=='`'){Literal+='`';++At;continue;}Closed=true;break;}
                Literal+=Text[At++];
            }
            if(!Closed)Error=TEXT("Invalid quoted expression string");
            auto O=Node(TEXT("literal"));O->SetStringField(TEXT("value"),Literal);return O;
        }
        FString Word;bool Escaped=false;
        while(At<Text.Len())
        {
            const TCHAR C=Text[At];
            if(C==':'&&IndexDepth>0)break;
            if(C=='\\'){Escaped=true;++At;if(At>=Text.Len()){Error=TEXT("Incomplete escape");break;}Word+=Text[At++];continue;}
            if(FString(TEXT("[]{}(),+*/%<>=!&|-#;^")).Contains(FString::Chr(C)))break;
            Word+=C;++At;
        }
        Word.TrimStartAndEndInline();
        if(Word.IsEmpty()){Error=TEXT("Expected expression value");return Node(TEXT("invalid"));}
        if(Take(TEXT("[")))
        {
            auto O=Node(TEXT("call"));const FString Name=Word.ToLower();O->SetStringField(TEXT("name"),Name);A Args;
            if(!Take(TEXT("]")))
            {
                // Expr already bounds depth and total nodes, including each argument.
                while(Error.IsEmpty())
                {
                    Args.Add(Obj(Expr(1,Depth+1)));
                    if(!Error.IsEmpty())return O;
                    if(Take(TEXT("]")))break;
                    if(!Take(TEXT(","))){Error=TEXT("Expected , or ] in ")+Name;return O;}
                }
            }
            O->SetArrayField(TEXT("args"),Args);
            const TMap<FString,int> Arity={{TEXT("isrefreshingquests"),0},{TEXT("testquestflag"),1},{TEXT("getqueststatus"),1},{TEXT("getquestktprogress"),1},{TEXT("getquestktrequired"),1},{TEXT("vtgetsetting"),1},{TEXT("vtgetmetastate"),0},{TEXT("vtsetmetastate"),1},{TEXT("vtsetsetting"),2},{TEXT("getobjectinternaltype"),1},{TEXT("istrue"),1},{TEXT("iif"),3},{TEXT("randint"),2},{TEXT("strlen"),1},{TEXT("cnumber"),1},{TEXT("floor"),1},{TEXT("ceiling"),1},{TEXT("round"),1},{TEXT("abs"),1},{TEXT("hexstr"),1},{TEXT("sqrt"),1},{TEXT("sin"),1},{TEXT("cos"),1},{TEXT("tan"),1},{TEXT("acos"),1},{TEXT("asin"),1},{TEXT("atan"),1},{TEXT("atan2"),2},{TEXT("touchvar"),1},{TEXT("getcharquadprop"),1},{TEXT("getchardoubleprop"),1},{TEXT("getcharboolprop"),1},{TEXT("wobjectgetintprop"),2},{TEXT("wobjectgetdoubleprop"),2},{TEXT("wobjectgetboolprop"),2},{TEXT("wobjectgetstringprop"),2},{TEXT("wobjectgethealth"),1},{TEXT("wobjectgethealthvalue"),1},{TEXT("wobjectgetstaminavalue"),1},{TEXT("wobjectgetmanavalue"),1},{TEXT("getcharintprop"),1},{TEXT("getcharvital_base"),1},{TEXT("getcharvital_current"),1},{TEXT("getcharvital_buffedmax"),1},{TEXT("getcharskill_traininglevel"),1},{TEXT("getcharattribute_base"),1},{TEXT("getcharattribute_buffed"),1},{TEXT("getcharskill_base"),1},{TEXT("getcharskill_buffed"),1},{TEXT("getplayerlandcell"),0},{TEXT("getcharburden"),0},{TEXT("getplayerlandblock"),0},{TEXT("getequippedweapontype"),0},{TEXT("coordinategetns"),1},{TEXT("coordinategetwe"),1},{TEXT("coordinategetz"),1},{TEXT("coordinateparse"),1},{TEXT("coordinatedistanceflat"),2},{TEXT("wobjectgetobjectclass"),1},{TEXT("wobjectgettemplatetype"),1},{TEXT("wobjectfindininventorybytemplatetype"),1},{TEXT("wobjectfindallinventorybytemplatetype"),1},{TEXT("getheading"),1},{TEXT("getheadingto"),1},{TEXT("wobjectgetid"),1},{TEXT("wobjecthasdata"),1},{TEXT("wobjectrequestdata"),1},{TEXT("wobjectlastidtime"),1},{TEXT("wobjectfindbyid"),1},{TEXT("wobjectisvalid"),1},{TEXT("wobjectgetopencontainer"),0},{TEXT("wobjectgetselection"),0},{TEXT("wobjectgetplayer"),0},{TEXT("actiontryselect"),1},{TEXT("actiontryequipanywand"),0},{TEXT("actiontrycastbyid"),1},{TEXT("actiontrycastbyidontarget"),2},{TEXT("getcancastspell_hunt"),1},{TEXT("getcancastspell_buff"),1},{TEXT("actiontrygiveitem"),2},{TEXT("getfellowids"),0},{TEXT("getfellownames"),0},{TEXT("getfellowshipcanrecruit"),0},{TEXT("getfellowshipcount"),0},{TEXT("getfellowshipisfull"),0},{TEXT("getfellowshipisleader"),0},{TEXT("getfellowshipisopen"),0},{TEXT("getfellowshipleaderid"),0},{TEXT("getfellowshiplocked"),0},{TEXT("getfellowshipname"),0},{TEXT("getfellowshipstatus"),0},{TEXT("isportaling"),0},{TEXT("setmotion"),2},{TEXT("getmotion"),1},{TEXT("clearmotion"),0},{TEXT("getbusystate"),0},{TEXT("getregexmatch"),2},{TEXT("iscasting"),0},{TEXT("getcombatstate"),0},{TEXT("delayexec"),2},{TEXT("clearexec"),1},{TEXT("vitae"),0},{TEXT("getspellexpiration"),1},{TEXT("getspellexpirationbyname"),1},{TEXT("getcooldownexpiration"),1},{TEXT("getgameticks"),0},{TEXT("getgamehour"),0},{TEXT("getgameday"),0},{TEXT("getgamemonth"),0},{TEXT("getgameyear"),0},{TEXT("getisday"),0},{TEXT("getisnight"),0},{TEXT("getminutesuntilday"),0},{TEXT("getminutesuntilnight"),0},{TEXT("getgamehourname"),1},{TEXT("getgamemonthname"),1},{TEXT("getunixtime"),0},{TEXT("getitemcountininventorybyname"),1},{TEXT("getitemcountininventorybynamerx"),1},{TEXT("getinventorycountbytemplatetype"),1},{TEXT("getworldname"),0},{TEXT("getcharacterindex"),1},{TEXT("setnextlogin"),1},{TEXT("clearnextlogin"),0},{TEXT("listadd"),2},{TEXT("listclear"),1},{TEXT("listcontains"),2},{TEXT("listcopy"),1},{TEXT("listsort"),-1},{TEXT("listcount"),1},{TEXT("listcreate"),-1},{TEXT("listgetitem"),2},{TEXT("listindexof"),2},{TEXT("listinsert"),3},{TEXT("listlastindexof"),2},{TEXT("listremove"),2},{TEXT("listremoveat"),2},{TEXT("listreverse"),1},{TEXT("wobjectfindininventorybynamerx"),1},{TEXT("wobjectfindallinventorybynamerx"),1},{TEXT("wobjectfindalllandscapebynamerx"),1},{TEXT("getisspellknown"),1},{TEXT("wobjectfindnearestbynameandobjectclass"),2},{TEXT("listfilter"),2},{TEXT("listmap"),2},{TEXT("listreduce"),2},{TEXT("listfromrange"),2},{TEXT("wobjectfindallinventory"),0},{TEXT("wobjectfindallbycontainer"),1},{TEXT("wobjectfindallbyobjectclass"),1},{TEXT("wobjectfindalllandscapebyobjectclass"),1},{TEXT("wobjectfindnearestbytemplatetype"),1},{TEXT("wobjectgettemplatetype"),1},{TEXT("ifthen"),-1},{TEXT("echo"),2},{TEXT("chatbox"),1},{TEXT("uiviewexists"),1},{TEXT("uiviewvisible"),1},{TEXT("uigetcontrol"),2},{TEXT("uisetlabel"),2},{TEXT("uisetvisible"),2},{TEXT("dictcreate"),-1},{TEXT("dictgetitem"),2},{TEXT("dictadditem"),3},{TEXT("dicthaskey"),2},{TEXT("dictremovekey"),2},{TEXT("dictkeys"),1},{TEXT("dictvalues"),1},{TEXT("dictsize"),1},{TEXT("dictclear"),1},{TEXT("dictcopy"),1},{TEXT("getgvar"),1},{TEXT("setgvar"),2},{TEXT("testgvar"),1},{TEXT("touchgvar"),1},{TEXT("cleargvar"),1},{TEXT("clearallgvars"),0},{TEXT("getpvar"),1},{TEXT("testpvar"),1},{TEXT("clearpvar"),1},{TEXT("touchpvar"),1},{TEXT("setpvar"),2},{TEXT("getvar"),1},{TEXT("setvar"),2},{TEXT("testvar"),1},{TEXT("clearvar"),1},{TEXT("clearallvars"),0},{TEXT("stopwatchcreate"),0},{TEXT("stopwatchstart"),1},{TEXT("stopwatchstop"),1},{TEXT("stopwatchelapsedseconds"),1},{TEXT("isfalse"),1},{TEXT("cstr"),1},{TEXT("cstrf"),2},{TEXT("wobjectfindnearestbyobjectclass"),1},{TEXT("wobjectfindnearestmonster"),0},{TEXT("wobjectfindnearestdoor"),0},{TEXT("wobjectfindininventorybyname"),1},{TEXT("wobjectgetisdooropen"),1},{TEXT("wobjectgetname"),1},{TEXT("wobjectgetphysicscoordinates"),1},{TEXT("getplayercoordinates"),0},{TEXT("coordinatedistancewithz"),2},{TEXT("coordinatetostring"),1},{TEXT("getcharstringprop"),1},{TEXT("actiontryuseitem"),1},{TEXT("actiontryapplyitem"),2},{TEXT("listpop"),-1},{TEXT("tostring"),1},{TEXT("vtmacroenabled"),0},{TEXT("setcombatstate"),1},{TEXT("getfreeitemslots"),-1},{TEXT("getfreecontainerslots"),-1},{TEXT("clearallpvars"),0},{TEXT("uboptset"),2},{TEXT("wobjectfindallinventorybyobjectclass"),1},{TEXT("wobjectfindallbynamerx"),1},{TEXT("wobjectfindallbytemplatetype"),1},{TEXT("ustopen"),0},{TEXT("ustadd"),1},{TEXT("ustsalvage"),0}};
            if(!Arity.Contains(Name))Error=TEXT("Expression function needs an adapter: ")+Name;
            else if(Name==TEXT("listsort")&&(Args.Num()<1||Args.Num()>2))Error=TEXT("listsort needs one or two arguments");
            else if(Name==TEXT("ifthen")&&(Args.Num()<2||Args.Num()>3))Error=TEXT("ifthen needs two or three arguments");
            else if(Name==TEXT("listpop")&&(Args.Num()<1||Args.Num()>2))Error=TEXT("listpop needs one or two arguments");
            else if((Name==TEXT("getfreeitemslots")||Name==TEXT("getfreecontainerslots"))&&Args.Num()>1)Error=TEXT("Invalid argument count: ")+Name;
            else if(Arity[Name]>=0&&Args.Num()!=Arity[Name])Error=TEXT("Invalid argument count: ")+Name;
            else if(Name==TEXT("wobjectfindnearestbynameandobjectclass")||Name==TEXT("wobjectfindalllandscapebynamerx")||Name==TEXT("wobjectfindallinventorybynamerx")||Name==TEXT("wobjectfindininventorybynamerx")||Name==TEXT("wobjectfindallbynamerx"))
            {
                const auto Pattern=Args[Name==TEXT("wobjectfindnearestbynameandobjectclass")?1:0]->AsObject();FString Op,Value;
                if(Pattern->TryGetStringField(TEXT("op"),Op)&&Op==TEXT("literal")&&Pattern->TryGetStringField(TEXT("value"),Value)&&!ACEVTProfile::IsSupportedPattern(Value))Error=TEXT("Unsupported object-name regex");
            }
            return O;
        }
        auto O=Node(TEXT("literal"));double Num=0;
        if(!Escaped&&LexTryParseString(Num,*Word)&&FMath::IsFinite(Num))O->SetNumberField(TEXT("value"),Num);
        else if(!Escaped&&(Word.Equals(TEXT("true"),ESearchCase::IgnoreCase)||Word.Equals(TEXT("false"),ESearchCase::IgnoreCase)))O->SetBoolField(TEXT("value"),Word.Equals(TEXT("true"),ESearchCase::IgnoreCase));
        else O->SetStringField(TEXT("value"),Word);return O;
    }
    J Postfix(int Depth)
    {
        auto Value=Atom(Depth);
        while(Error.IsEmpty()&&Take(TEXT("{")))
        {
            TGuardValue<int> InIndex(IndexDepth,IndexDepth+1);
            auto Access=Node(TEXT("index"));Access->SetObjectField(TEXT("left"),Value);Space();
            if(At<Text.Len()&&Text[At]!=':')Access->SetObjectField(TEXT("start"),Expr(2,Depth+1));
            if(Take(TEXT(":")))
            {
                Access->SetBoolField(TEXT("range"),true);Space();
                if(At<Text.Len()&&Text[At]!='}')Access->SetObjectField(TEXT("end"),Expr(2,Depth+1));
            }
            if(!Take(TEXT("}"))){Error=TEXT("Missing closing brace in index");break;}
            Value=Access;
        }
        return Value;
    }
    J Expr(int Min,int Depth)
    {
        auto Left=Postfix(Depth);while(Error.IsEmpty())
        {
            Space();FString Op;int Prec=0;
            for(const auto& Pair:TArray<TPair<FString,int>>{{TEXT(";"),1},{TEXT("||"),2},{TEXT("&&"),2},{TEXT("|"),7},{TEXT("&"),7},{TEXT("^"),7},{TEXT("<<"),8},{TEXT(">>"),8},{TEXT("=="),3},{TEXT("!="),3},{TEXT("<="),3},{TEXT(">="),3},{TEXT("<"),3},{TEXT(">"),3},{TEXT("#"),4},{TEXT("+"),5},{TEXT("-"),5},{TEXT("*"),6},{TEXT("/"),6},{TEXT("%"),6}})
                if(Text.Mid(At,Pair.Key.Len())==Pair.Key){Op=Pair.Key;Prec=Pair.Value;break;}
            if(Prec<Min||Op.IsEmpty())break;At+=Op.Len();auto O=Node(Op);O->SetObjectField(TEXT("left"),Left);O->SetObjectField(TEXT("right"),Expr(Prec+1,Depth+1));Left=O;
        }
        return Left;
    }
};
