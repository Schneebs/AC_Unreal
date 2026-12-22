# Replay clicks on the original Mag-Tools Filters list and send lines to its real interceptors.
function New-MagChatFilterEvents($Expected) {
    $player = '<Tell:IIDString:1342177281:Scout>Scout<\Tell>'
    $fellow = '[Fellowship] <Tell:IIDString:0:Master Arbitrator>Master Arbitrator<\Tell>'
    $cases = [ordered]@{
        'Attack Evades' = 'Drudge evaded your attack.'
        'Defense Evades' = 'You evaded Drudge!'
        'Attack Resists' = 'Drudge resists your spell'
        'Defense Resists' = @('You resist the spell cast by Drudge', 'You have no appropriate targets equipped for this spell.', 'You are an invalid target for the spell of Drudge.', 'Drudge tried to cast a spell on you, but was too far away!')
        'NPK Fails' = @('You fail to affect Scout because you are not a player killer!', 'Scout fails to affect you because Scout is not a player killer!')
        'Dirty Fighting' = 'Dirty Fighting! Scout delivers a Bleeding Assault to Drudge!'
        'Monster Deaths' = 'You killed Drudge!'
        'Spell Casting - Mine' = 'You say, "Zojak Quasith"'
        'Spell Casting - Others' = "$player says, `"Malar Zojak`""
        'Spell Cast Fizzles' = 'Your spell fizzled.'
        'Comp Usage' = 'The spell consumed the following components: Prismatic Taper'
        'Spell Expires' = @('Armor Self has expired.', 'The enchantments have expired.')
        'Healing Kit Success' = 'You expertly heal yourself for 40 Health points.'
        'Healing Kit Fail' = 'You fail to heal yourself. Your kit has 2 uses left.'
        'Salvaging' = 'You obtain 4 units using your knowledge of Salvaging.'
        'Salvaging Fails' = @('Salvaging Failed!', 'The following were not suitable for salvaging: Sword')
        'Aura Of Craftman Spam' = 'Your Aura of the Craftman augmentation increased your skill by 5!'
        'Mana Stone Usage' = @('The Mana Stone gives 100 points of mana.', 'The Mana Stone drains 90 mana.', 'You need 50 more mana to fully charge your items.', 'The Mana Stone is destroyed.')
        'Trade/Buff Bot Spam' = @("$player says, `"Buying scarabs! -t-`"", "$player says, `"Free buffs -b-`"", 'Scout waves. -t-')
        'Someone failed to assess you' = 'Scout tried and failed to assess you!'
        'Kill Task Complete' = 'You have killed 10 Drudges! Your task is complete!'
        'Vendor Tells' = 'Grocer tells you, "Fresh bread."'
        'Monster Tells' = 'Drudge tells you, "Go away."'
        'NPC Chatter' = 'Scribe says, "Welcome."'
        'Master Arbitrator Spam' = @('Master Arbitrator tells you, "You shall be known as a champion."', "$fellow says, `"Your fellowship is ready.`"")
        'All Master Arbitrator Chat' = @('Master Arbitrator says, "Good luck!"', 'Your fellowship is now locked. If you leave, you have 15 minutes to be recruited.')
        "Status Text: You're too busy!" = "You're too busy!"
        'Status Text: Casting ...' = 'Casting Heal Other I'
        'Status Text: All' = 'Your level is too low.'
    }
    $exceptions = @{
        'Spell Expires' = @('Brilliance has expired.', 'Prodigal Strength has expired.', 'Spectral Aura has expired.', '[General] <Tell:IIDString:0:Scout>Scout<\Tell> says, "Armor Self has expired."')
        'Vendor Tells' = @('Drudge tells you, "Fresh bread."', "$player tells you, `"Fresh bread.`"")
        'Monster Tells' = 'Grocer tells you, "Go away."'
        'NPC Chatter' = @("$player says, `"Welcome.`"", 'Unknown says, "Welcome."')
        'Master Arbitrator Spam' = 'Master Arbitrator tells you, "Good luck!"'
        'Spell Casting - Others' = @('Scribe says, "Malar Zojak"', 'You say, "Malar Zojak"')
        'Trade/Buff Bot Spam' = 'Scribe says, "Free buffs -b-"'
        "Status Text: You're too busy!" = "You're too busy to trade."
        'Status Text: Casting ...' = 'Finished Casting Heal Other I'
    }
    function Send-Probe($Message, $Color, $ChatEaten, $StatusEaten) {
        $ticket = 100 + $Expected.Count
        $status = [int]($Color -in 26,48)
        $Expected[$ticket] = @{ Result="CHATRESULT`t$ticket`t$ChatEaten`t$StatusEaten"; Case="$label / $Message" }
        "CHATQUERY`t$ticket`t$Color`t$status`t0`t$(Encode $Message)"
    }
    foreach ($object in @(@(81,'Grocer',25), @(82,'Drudge',5), @(83,'Scribe',37))) {
        "OBJECT`t$($object[0])`t$(Encode $object[1])`t$($object[2])`t0`t0`t0`t0`t0`t0`t0`t218103808`t1"
    }
    foreach ($label in $cases.Keys) {
        $status = $label.StartsWith('Status Text:')
        $color = if ($status) {26} else {6}
        $messages = @($cases[$label])
        Send-Probe $messages[0] $color 0 0
        "UI`tselect`tFiltersList`t$label`t0"
        foreach ($message in $messages) {
            Send-Probe $message $color ([int]!$status) ([int]$status)
            if ($status) {Send-Probe $message 48 0 1; Send-Probe $message 6 0 0}
        }
        foreach ($exception in $exceptions[$label]) {Send-Probe $exception $color 0 0}
        "UI`tselect`tFiltersList`t$label`t0"
        Send-Probe $messages[0] $color 0 0
    }
}
