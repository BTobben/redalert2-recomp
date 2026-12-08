# Red Alert 2 Recomp installeren en updaten

[English](install-and-update.md) · Nederlands

Gebruik de ZIP voor **Windows x64** of **Linux x86-64** uit de [Releases van deze fork](https://github.com/BTobben/redalert2-recomp/releases/latest). De ZIP bevat de setup, updater en bouwbestanden. Recomp wordt op je pc gebouwd met je eigen spelbestanden. Voor een nieuwe cd-installatie heb je de originele Engelstalige **Allied**- en **Soviet**-cd van Red Alert 2 nodig, als schijf, uitgepakte map of ISO/MDF-image.

Pak de hele ZIP uit en laat alle bestanden bij elkaar. Open op Windows `RedAlert2-Setup.exe`. Open op Linux `RedAlert2-Setup-Linux`. Als je archiefprogramma het uitvoerbare kenmerk heeft weggelaten, open dan een terminal in de uitgepakte map en voer het volgende uit.

```sh
chmod +x RedAlert2-Setup-Linux
./RedAlert2-Setup-Linux
```

Windows Setup opent een eigen venster. Op Linux opent de wizard lokaal in je browser. Houd op Linux dat tabblad open tijdens het bouwen. Reserveer voor de eerste build circa 6 GB vrije schijfruimte en reken op 30 tot 60 minuten, afhankelijk van je pc. Onder Linux meldt de setup welke ontwikkelpakketten nog nodig zijn, zoals SDL2, SDL2_ttf, FFmpeg en de bouwtools. Windows kan om toestemming vragen om bouwtools te installeren en de officiële spelupdate toe te passen.

![Hoofdmenu met Installeren en Updaten](screenshots/cdsetup/01-hoofdmenu.png)

## Meer opties in het hoofdmenu

- **Serienummer toewijzen** slaat jouw eigen Red Alert 2-serienummer per installatie op. Werk een oudere Recomp-build eerst bij en herstart het spel na het opslaan.
- **Cd-image koppelen** onthoudt een ISO-, MDF- of MDS-pad per disc en vult de keuze op de installatiepagina in. Houd bij MDS het bijbehorende MDF-bestand in dezelfde map. De koppelingen blijven bewaard als je Setup uit dezelfde map opnieuw opent. Laat de imagebestanden op hun opgeslagen locatie staan. Bij een bestaande installatie open je **Cd-images koppelen** vanuit **Updaten**. Sluit het spel, kies **Cd-bestanden toevoegen** en start het spel opnieuw. Setup voegt de ontbrekende cd-bestanden uit je eigen images toe. Een verhuisd image kun je later opnieuw aanwijzen.
- **Verwijderen** sluit aan op de mapinstallatie. Kies en bevestig de Recomp-map. Setup verplaatst die met je saves, instellingen en mods naar een herstelmap ernaast. De wizard toont het herstelpad.

## Nieuwe installatie

1. Kies **Installeren**. Selecteer de **Allied-cd** bij CD 1 en de **Soviet-cd** bij CD 2. Gebruik **Allied-cd inlezen voor één cd-station** op Windows of **Eén cd-station?** op Linux als je fysieke cd’s in dezelfde speler wilt wisselen. Bij een MDS houd je het bijbehorende MDF-bestand in dezelfde map.
2. Klik op **Installeren**. De setup leest de spelbestanden in, past Westwoods officiële 1.006-update toe en bouwt Recomp. Het Windows-venster toont het bouwlog onderaan. Op Linux open je **Installatielog**.
3. Klik na afloop op **Spelen**. Voor een volgende start gebruik je de snelkoppeling of het startbestand dat de setup in je Recomp-map heeft aangemaakt.

![Keuze van de Allied- en Soviet-cd](screenshots/cdsetup/02-cds-kiezen.png)

![Installatie draait met een voortgangsbalk en installatielog](screenshots/cdsetup/03-installatie-bezig.png)

![Installatie afgerond met de knop Spelen](screenshots/cdsetup/04-installatie-klaar.png)

## Bestaande Recomp-installatie updaten

Je kunt rechtstreeks bijwerken vanaf de originele Recomp v0.1.4 of een eerdere releasekandidaat van deze fork. De bestaande installatie van Red Alert 2 levert de spelbestanden. Op Linux bouwt Setup de 64-bit versie en neemt het de vorige beeldinstellingen over als de 64-bit versie nog geen instellingenbestand heeft.

1. Sluit Red Alert 2 en pak de nieuwe ZIP uit in een eigen map. Start daar de updater.
2. Kies **Updaten**. Selecteer de **bestaande Recomp-map** die `run_lift.py` en `game/` bevat. Windows controleert de gevonden of gekozen map automatisch. Op Linux klik je op **Locatie controleren**.
3. Klik bij de gevonden installatie op **Updaten**. De updater controleert de bronbestanden, maakt een back-up van de bestanden die hij vervangt en bouwt Recomp in de bestaande map. Saves en persoonlijke spelinstellingen blijven in die map staan.
4. Wacht tot de build is afgerond en start het spel vanuit je bestaande installatie. Op Windows staat het back-uppad in het bouwlog. Op Linux vind je het onder **Geavanceerde instellingen → Back-upmap**.

![Bestaande Recomp-map kiezen](screenshots/cdsetup/05-updatemap-kiezen.png)

![Gecontroleerde installatie met de knop Updaten](screenshots/cdsetup/06-update-beschikbaar.png)

![Update voltooid met back-up en status van het HD-pakket](screenshots/cdsetup/07-update-klaar.png)

## Programmamap en snelkoppelingen op Windows

Als je installatie in Downloads of op het bureaublad staat, kies je na **Updaten** of **Opnieuw bouwen** in welke map Setup moet bouwen. Kies je de programmamap, dan kopieert Setup eerst je installatie, inclusief opgeslagen spellen en instellingen. Daarna bouwt Setup in de programmamap. Staat daar al een installatie, dan kun je die rechtstreeks bijwerken. Je kunt ook in de huidige map bouwen of annuleren.

Na een geslaagde build biedt Setup aan om snelkoppelingen op het bureaublad en in het Startmenu te maken of te herstellen. Bij een eerste installatie vanaf cd kun je na de build ook de programmamap kiezen. Via **Programmamap en snelkoppelingen** kun je deze opties later beheren.

## Windows-build herstellen

Setup vernieuwt de CMake-cache als de installatie is verplaatst of als je een andere pcrecomp-toolkit gebruikt. Als MSVC te weinig heapgeheugen heeft, probeert Setup het met één compilatietaak en kan het de optimalisatie verlagen voor de gegenereerde bronbestanden die de compiler noemt. Als de build alsnog stopt, toont de wizard de fout in het bouwlog. Het volledige log staat als `setup.log` in de installatiemap.

Zonder opgeslagen overrides kiest de Windows-versie de slagveldresolutie op basis van het scherm, de processor en het RAM. Op een geschikte pc met minstens 1 GB toegewezen videogeheugen op de standaardadapter kiest het spel 2× voertuigweergave. Op lichtere Windows-systemen kiest het 1× met randverzachting. Je kunt beide instellingen wijzigen via F10.

Valt de game onverwacht uit in de Windows-versie, voeg dan indien aanwezig `build-game/crash.log` uit de installatiemap toe.

## HD-artwork

Na een geslaagde installatie of update bereidt de wizard het pakket uit je lokale spelbestanden voor. Een geldig bestaand pakket wordt hergebruikt. Op een geschikte losse Vulkan-GPU gebruikt de wizard Real-ESRGAN voor grote ondoorzichtige afbeeldingen. De wizard mengt het 2×-resultaat met het bronartwork om textuur en kleuren te behouden. Kleine afbeeldingen en geïndexeerde sprites worden op de CPU verwerkt. Als een GPU-resultaat de kwaliteitscontrole niet doorstaat, maakt de wizard die afbeelding opnieuw met de lokale 2×-CPU-methode. Kies de methode of sla voorbereiding over onder **HD-artwork** op Windows of **Geavanceerde instellingen → HD-artwork voorbereiden** op Linux. Het spel laadt het resultaat uit `hd-textures/game-artwork/`.

Voor een nieuw spelpakket gebruikt Automatisch het lichtgewicht filter als er geen geschikte losse GPU is. Kies **Lichtgewicht filter · CPU, offline** om die methode zelf te selecteren. Het bereidt grote ondoorzichtige beelden voor met een 2×-filter dat op synthetische vormen is getraind. De 3.400 bytes aan coëfficiënten zitten in Setup. Je hebt hiervoor geen modeldownload, Python of GPU nodig. Setup kiest de bronbestanden en bewaart de uitvoer op dezelfde manier als bij de andere methodes. Kleine iconen en geïndexeerde sprites behouden hun bestaande filters.

### Beeldproeven

De beeldproeven staan onder **HD-artwork** op Windows en **Geavanceerde instellingen → HD-artwork voorbereiden → Beeldproeven** op Linux. Vink **Terreinproeven voorbereiden**, **Menu-artwork en contourbeeld voorbereiden** of beide aan. De wizard voert de gekozen proeven uit na een geslaagde installatie of update. Kies bij een speelbare installatie **Artwork voorbereiden** op Windows of **Gekozen beeldproeven nu voorbereiden** op Linux om de proeven zonder nieuwe build uit te voeren.

De terreinproef toont een stadsweg en een zandweg naast hun 2×-CPU-versies, waaronder het lichtgewicht filter. De menuproef exporteert de originele radarillustratie, twee 2×-CPU-versies en een contourbeeld op bronresolutie voor een lokale beeldbewerker. Kies **Beeldproeven openen** op Windows om de map te openen. Klik op Linux op een afbeelding voor de PNG op volledig formaat. De wizard leest je eigen spelbestanden en slaat de resultaten op in `hd-textures/visual-previews/`. Bij dezelfde bronafbeeldingen gebruikt hij eerder gecontroleerde bestanden opnieuw. De proefbeelden zijn bedoeld voor vergelijking en bewerking. De game laadt ondersteund HD-artwork uit het afzonderlijke spelpakket.

De screenshots tonen de Linux-wizard met voorbeeldpaden en testbestanden. Op Windows beheer je je installatiemap en snelkoppelingen via **Programmamap en snelkoppelingen**.
