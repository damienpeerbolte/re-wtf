#pragma once

struct Texts {
    const wchar_t *title, *intro, *update, *updateIntro, *same, *sameIntro, *newer, *newerIntro, *onComputer, *inSetup, *reinstall, *folder, *change, *desktop, *install, *updateNow, *facts, *licence;
    const wchar_t *busy, *done, *doneIntro, *start, *close, *noWebView, *getWebView;
    const wchar_t *leaving, *leavingIntro, *erase, *eraseWarning, *remove, *removeAll, *removing, *removed, *removedIntro, *erasedIntro;
    const wchar_t *failed, *again, *running, *denied, *deniedRemove, *diskFull, *damaged, *other, *notOurs;
};

constexpr Texts kEnglish{
    L"GET IN.", L"Your mail, on your computer. No middleman.",
    L"NEW STUFF.", L"This replaces the program. Your mail, accounts and settings stay.",
    L"ALREADY IN.", L"This version is already here. Install it again if something broke; your mail, accounts and settings stay.",
    L"TOO OLD.", L"You already have a newer version. Keep that one, or uninstall it first.",
    L"On this computer", L"In this setup", L"Reinstall",
    L"Folder", L"Change", L"Put an icon on the desktop", L"Install", L"Update",
    L"No admin rights. Nothing gets downloaded.", L"Free for non-commercial use. The licences come along in the folder.",
    L"HOLD ON.", L"YOU'RE IN.", L"RE:WTF is in your Start menu.", L"Start RE:WTF", L"Close",
    L"This computer misses Microsoft WebView2. Without it you can't read or write mail.", L"Get WebView2",
    L"LEAVING?", L"This removes the program. Mail on the server stays where it is.",
    L"Also erase my mail, accounts and settings from this computer",
    L"Drafts, notes and anything else that only lives here will be gone for good.",
    L"Uninstall", L"Uninstall and erase", L"CLEANING UP.", L"GONE.", L"Your mail and settings are still on this computer, in case you come back.",
    L"Your mail, accounts and settings are gone from this computer too.",
    L"WTF.", L"Try again",
    L"RE:WTF is still running. Quit it with the icon next to the clock, then try again.",
    L"Windows won't let me write in this folder. Choose another one.", L"Windows won't let me remove some files. Try again after a restart.",
    L"The disk is full. Make some room and try again.", L"This setup file is damaged. Download it again.",
    L"Something went wrong. Try again after a restart.", L"I can't find an installed copy of RE:WTF here.",
};

constexpr Texts kDutch{
    L"KOM ERIN.", L"Jouw mail, op jouw computer. Niemand ertussen.",
    L"NIEUW SPUL.", L"Dit vervangt het programma. Je mail, accounts en instellingen blijven staan.",
    L"AL BINNEN.", L"Deze versie staat er al. Installeer hem opnieuw als er iets stuk is; je mail, accounts en instellingen blijven staan.",
    L"TE OUD.", L"Je hebt al een nieuwere versie. Houd die, of verwijder hem eerst.",
    L"Op deze computer", L"In deze setup", L"Herinstalleren",
    L"Map", L"Wijzigen", L"Zet een pictogram op het bureaublad", L"Installeren", L"Bijwerken",
    L"Geen beheerdersrechten nodig. Er wordt niets gedownload.", L"Gratis voor niet-commercieel gebruik. De licenties staan straks in de map.",
    L"MOMENT.", L"JE BENT BINNEN.", L"RE:WTF staat in je startmenu.", L"Start RE:WTF", L"Sluiten",
    L"Op deze computer ontbreekt Microsoft WebView2. Zonder kun je geen mail lezen of schrijven.", L"Haal WebView2",
    L"GA JE WEG?", L"Dit verwijdert het programma. Mail op de server blijft staan.",
    L"Wis ook mail, accounts en instellingen op deze pc",
    L"Concepten, notities en alles wat alleen hier staat ben je dan voorgoed kwijt.",
    L"Verwijderen", L"Verwijderen en wissen", L"OPRUIMEN.", L"WEG.", L"Je mail en instellingen staan nog op deze computer, voor als je terugkomt.",
    L"Je mail, accounts en instellingen zijn ook van deze computer verdwenen.",
    L"WTF.", L"Opnieuw",
    L"RE:WTF is nog open. Sluit het af via het pictogram naast de klok en probeer het opnieuw.",
    L"Ik mag van Windows niet in deze map schrijven. Kies een andere.", L"Ik mag van Windows sommige bestanden niet verwijderen. Probeer het na een herstart opnieuw.",
    L"De schijf is vol. Maak ruimte en probeer het opnieuw.", L"Dit setupbestand is beschadigd. Download het opnieuw.",
    L"Er ging iets mis. Probeer het na een herstart opnieuw.", L"Ik vind hier geen geïnstalleerde RE:WTF.",
};
