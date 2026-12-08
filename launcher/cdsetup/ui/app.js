"use strict";

const byId = id => document.getElementById(id);
const form = byId("setup");
const sourceFields = byId("sources");
const install = byId("install");
const play = byId("play");
const rebuild = byId("rebuild");
const exit = byId("exit");
const allied = byId("allied");
const soviet = byId("soviet");
const notice = byId("notice");
const single = byId("single");
const swap = byId("swap");
const capture = byId("capture");
const swapHint = byId("swap-hint");
const progress = byId("progress");
const log = byId("log");

let current = {status: "idle", log: []};
let busy = false;
let snapshot = false;
let swapOpen = false;
let timer;
const keepAlive = window.setInterval(() => {
  if (current.status !== "running" && !busy) request("state").catch(() => {});
}, 20000);

async function request(action, parameters) {
  const options = action === "state" ? {} : {method: "POST"};
  if (parameters) {
    options.headers = {"Content-Type": "application/json"};
    options.body = JSON.stringify(parameters);
  }
  const response = await fetch("api/" + action, options);
  if (response.status === 204) return null;
  const data = await response.json();
  if (!response.ok) throw new Error(data.error);
  return data;
}

const hdViews = ["install", "update"].map(name => {
  const panel = byId("hd-" + name);
  panel.append(byId("hd-panel").content.cloneNode(true));
  const source = panel.querySelector("input");
  const browse = panel.querySelector("[data-kind]");
  source.id = "hd-source-" + name;
  browse.dataset.field = source.id;
  const method = panel.querySelector("[data-hd-method]");
  method.id = "hd-method-" + name;
  panel.querySelector('[data-hd-label="source"]').htmlFor = source.id;
  panel.querySelector('[data-hd-label="method"]').htmlFor = method.id;
  const gpuInfo = panel.querySelector("[data-hd-gpu]");
  return {name, source, method, gpuInfo, browse, run: panel.querySelector("[data-hd-run]"),
    status: panel.querySelector("[data-hd-status]"), details: panel.querySelector("details"),
    terrain: panel.querySelector("[data-preview-terrain]"), menu: panel.querySelector("[data-preview-menu]"),
    previewDetails: panel.querySelector("[data-preview-details]"), previewRun: panel.querySelector("[data-preview-run]"),
    previewStatus: panel.querySelector("[data-preview-status]"), results: panel.querySelector("[data-preview-results]")};
});
const [hdInstall, hdUpdate] = hdViews;

const languageMenu = byId("language");
const english = new Map(Object.entries({
  "Kies HD-artwork of een beeldproef.": "Select HD artwork or a preview.",
  "Beeldproef voorbereiden": "Preparing artwork preview",
  "Het originele menu-artwork kon niet worden voorbereid.": "The original menu artwork could not be prepared.",
  "Stadsweg": "City road",
  "Zandweg": "Dirt road",
  "Hoofdmenu": "Main menu artwork",
  "Bronbeeld": "Source image",
  "Bronbeeld op 2×": "Source image at 2×",
  "CPU-filter op 2×": "CPU filter at 2×",
  "Lichtgewicht filter op 2×": "Compact learned filter at 2×",
  "Contourbeeld": "Edge guide",
  "Bestaande beeldproef gebruikt": "Existing preview reused",
  "Lokaal opgeslagen in hd-textures/visual-previews/.": "Saved locally in hd-textures/visual-previews/.",
  "Beeldproef kon niet worden gemaakt. Bekijk het logboek voor details.": "The preview could not be generated. See the log for details.",
  "PNG-map voorbereiden": "Reading PNG folder",
  "Kies een geldige methode voor het HD-artwork.": "Choose a valid method for HD artwork.",
  "Real-ESRGAN niet beschikbaar. Verder met CPU.": "Real-ESRGAN unavailable. Continuing on the CPU.",
  "HD-afbeeldingen maken op de CPU": "Upscaling images on the CPU",
  "Real-ESRGAN voorbereiden": "Preparing Real-ESRGAN",
  "Kies een map met eigen PNG-bestanden.": "Select a folder with your own PNG files.",
  "Kies het volledige pad naar je PNG-map.": "Enter the full path to your PNG folder.",
  "De PNG-map kon niet worden geopend.": "Could not open the PNG folder.",
  "De gekozen map bevat geen PNG-bestanden.": "The selected folder has no PNG files.",
  "Naar de programmamap?": "Use your programs folder?",
  "Snelkoppelingen toevoegen?": "Add game shortcuts?",
  "Kopiëren en verdergaan": "Copy and continue",
  "Installatie gebruiken": "Use this installation",
  "Snelkoppelingen opslaan": "Save shortcuts",
  "Bestanden worden gekopieerd…": "Copying files…",
  "Snelkoppelingen worden bijgewerkt…": "Updating shortcuts…",
  "De doelmap is al in gebruik.": "The destination folder is already in use.",
  "Setup kopieert de installatie eerst naar de programmamap. Je huidige map blijft bewaard.": "Setup will first copy the installation to the programs folder. Your current folder will be kept.",
  "In deze programmamap staat al een installatie die je kunt bijwerken.": "Setup can update the installation already in this programs folder.",
  "Installatie naar de programmamap kopiëren…": "Copying installation to the programs folder…",
  "Serienummer lokaal opgeslagen. Start de bijgewerkte game om het te gebruiken.": "Serial saved locally. Start the updated game to use it.",
  "Deze Recomp-installatie volledig naar een herstelmap verplaatsen?": "Move this entire Recomp installation to a recovery folder?",
  "Cd-bestanden staan klaar. Start Red Alert 2 opnieuw.": "CD data is ready. Restart Red Alert 2 to use it.",
  "Imagepad opgeslagen.": "Image path saved.",
  "Cd-bestanden worden toegevoegd…": "Adding CD data…",
  "Terug naar Updaten": "Back to Update",
  "Kies twee bereikbare cd-images, één voor Allied en één voor Soviet.": "Choose two accessible CD images, one for Allied and one for Soviet.",
  "Installeer Python 3 om de cd-bestanden aan de installatie toe te voegen.": "Install Python 3 to add CD data to the installation.",
  "Installatie verplaatst naar": "Installation moved to",
  "Een snelkoppeling kon niet worden verwijderd.": "A shortcut could not be removed.",
  "Vul je eigen numerieke Red Alert 2-serienummer in.": "Enter your own numeric Red Alert 2 serial key.",
  "Je werkt nu in de programmamap.": "You are now using the programs folder.",
  "Installatiemap controleren…": "Checking the installation folder…",
  "Map controleren…": "Checking folder…",
  "Wordt bijgewerkt…": "Updating…",
  "Spelfuncties omzetten": "Translating game functions",
  "Installatie afronden": "Finishing setup",
  "Compileren": "Compiling",
  "Resterende tijd bepalen…": "Estimating time remaining…",
  "geen nieuwe voortgang": "no new progress",
  "Snelkoppelingen bijgewerkt.": "Shortcuts updated.",
  "Dit INI-bestand heeft een niet-ondersteunde tekstcodering.": "This INI file uses an unsupported text encoding.",
  "Bestaande installatie": "Existing installation",
  "Recomp-installatie gevonden.": "Recomp installation found.",
  "De bronbestanden zijn actueel. Je kunt opnieuw bouwen.": "The source files are current. You can rebuild the game.",
  "De update uit dit pakket is beschikbaar.": "The update in this package is available.",
  "Het venster is voorbereid. Open Lossless Scaling om je spelprofiel te kiezen.": "The game window is ready. Open Lossless Scaling to select your game profile.",
  "Beeldinstellingen opgeslagen. Start het spel opnieuw.": "Display settings saved. Restart the game.",
  "Sluit het spel voordat je de beeldinstellingen opslaat.": "Close the game before saving display settings.",
  "Bouw Recomp eerst om de beeldmodus te kiezen.": "Build Recomp before choosing a display mode.",
  "Recomp is bijgewerkt en gebouwd.": "Recomp has been updated and built.",
  "Yuri’s Revenge gevonden. Gebruik de officiële CnCNet-client voor online spelen.": "Yuri’s Revenge found. Use the official CnCNet client to play online.",
  "CnCNet vereist ook Yuri’s Revenge. De twee RA2-cd’s bevatten alleen het basisspel.": "CnCNet also requires Yuri’s Revenge. The two RA2 discs contain the base game only.",
  "Klaar om te spelen": "Ready to play",
  "Installatie bezig": "Installing",
  "Met F10 kies je tijdens het spelen je beeldfilter.": "Press F10 while playing to choose a display filter.",
  "De eerste build kan enige tijd duren. Je kunt de voortgang hieronder volgen.": "The first build may take a while. You can follow its progress below.",
  "De spelbestanden zijn ingelezen. Je kunt de installatie hervatten.": "The game files are ready. You can resume setup.",
  "De verbinding met het installatieprogramma is verbroken.": "Lost connection to the installer.",
  "Cd 1 wordt ingelezen…": "Copying disc 1…",
  "Allied-cd ingelezen": "Allied CD copied",
  "Plaats nu de Soviet-cd in hetzelfde station en selecteer het bij cd 2.": "Insert the Soviet CD in the same drive and select it for disc 2.",
  "Installatieprogramma afgesloten": "Setup closed",
  "Je kunt dit venster sluiten.": "You can close this window.",
  "Installatie voorbereiden": "Preparing installation",
  "Deze actie is alleen beschikbaar in het installatievenster.": "This action is only available in the setup window.",
  "Kies een station, map of image.": "Choose a drive, folder or disc image.",
  "Wacht tot de huidige actie is afgerond.": "Wait for the current action to finish.",
  "Vul een volledig pad naar de installatiemap in.": "Enter the full path to the installation folder.",
  "Hier is geen Recomp-installatie met game/game.exe gevonden.": "No Recomp installation containing game/game.exe was found here.",
  "Rond eerst de installatie af.": "Finish the installation first.",
  "Kies het station met de Allied-cd.": "Choose the drive containing the Allied CD.",
  "Plaats de Allied-cd en kies de hoofdmap van het station.": "Insert the Allied CD and select the root folder of the drive.",
  "De cd-keuze kon niet worden gelezen.": "Could not read the disc selection.",
  "Kies het officiële Engelstalige 1.006-updatebestand.": "Choose the official English 1.006 update file.",
  "Kies de twee cd’s om de installatie te beginnen.": "Choose both discs to start the installation.",
  "Lees eerst de Allied-cd in.": "Copy the Allied CD first.",
  "Kies voor elke cd een eigen bron.": "Choose a separate source for each disc.",
  "De build eindigde zonder een speelbare installatie.": "The build finished without producing a playable installation.",
  "Windows heeft het verzoek om toestemming geannuleerd.": "Windows cancelled the permission request.",
  "Vul het volledige pad in of installeer Zenity of KDialog om te bladeren.": "Enter the full path or install Zenity or KDialog to browse.",
  "De bestandskiezer kon niet openen. Vul het volledige pad in.": "The file picker could not open. Enter the full path.",
  "kies een volledig pad naar een station, map of image": "enter the full path to a drive, folder or image",
  "de gekozen locatie is niet leesbaar": "the selected location cannot be read",
  "kies een map of een ISO-, MDF- of MDS-bestand": "choose a folder or an ISO, MDF or MDS file"
}));
const labels = new Map();
for (const element of document.querySelectorAll("[data-en]")) {
  labels.set(element, element.textContent);
  english.set(element.textContent, element.dataset.en);
}
const attributes = [];
for (const [attribute, key] of [["aria-label", "enAria"], ["placeholder", "enPlaceholder"]]) {
  for (const element of document.querySelectorAll("[" + attribute + "]")) {
    if (element.dataset[key]) attributes.push({element, attribute, nl: element.getAttribute(attribute), en: element.dataset[key]});
  }
}

function translated(message) {
  if (languageMenu.value !== "en" || !message) return message;
  if (english.has(message)) return english.get(message);
  const disc = /^Cd ([12]): (.*)\.$/.exec(message);
  if (disc) return "Disc " + disc[1] + ": " + translated(disc[2]) + ".";
  return message.replace(/^HD-pakket opgeslagen in /, "HD pack saved in ")
    .replace(/^Bestaand HD-pakket gebruikt: /, "Existing HD pack reused: ")
    .replace(/^HD-artwork afgebroken: /, "HD artwork preparation stopped: ")
    .replace(/^HD-pakket met CPU-terugval opgeslagen in /, "HD pack with CPU fallback saved in ")
    .replace(/^HD-afbeeldingen op de CPU hersteld /, "Images regenerated on the CPU ")
    .replace(/^HD-afbeeldingen maken op de CPU /, "Upscaling images on the CPU ")
    .replace(/^HD-afbeeldingen maken /, "Upscaling images ")
    .replace(/^Versieconflict in /, "Version conflict in ").replace(/^Onvolledig installatiepakket: /, "Incomplete setup package: ").replace(/^Looptijd /, "Elapsed ")
    .replace(/^Cd-bestanden toevoegen mislukt[.] /, "Could not add CD data. ")
    .replace(/^Red Alert 2 kon niet starten: /, "Red Alert 2 could not start: ")
    .replace(/^De Allied-cd kon niet worden gekopieerd: /, "Could not copy the Allied CD: ")
    .replace(/^Installatie afgebroken (.*)\. Bekijk het installatielog voor de laatste stap\.$/, "Installation stopped $1. See the installation log for the last step.");
}

function setLabel(element, message) {
  labels.set(element, message);
  element.textContent = translated(message);
}

function applyLanguage() {
  const language = languageMenu.value;
  document.documentElement.lang = language;
  for (const [element, message] of labels) element.textContent = translated(message);
  for (const item of attributes) item.element.setAttribute(item.attribute, item[language]);
  if (snapshot) allied.value = translated("Allied-cd ingelezen");
  renderVisualPreviews(current);
}

languageMenu.value = sessionStorage.getItem("setupLanguage") === "en" ? "en" : "nl";
languageMenu.addEventListener("change", () => {
  applyLanguage();
  sessionStorage.setItem("setupLanguage", languageMenu.value);
});
applyLanguage();

function notify(message) {
  setLabel(notice, message);
  notice.hidden = !message;
}

const shell = document.querySelector(".installer");
let screen = "home";
let mediaFromUpdate = false;

const maintenanceTitles = {serial: "Serienummer toewijzen", media: "Cd-image koppelen", uninstall: "Verwijderen"};

function openScreen(name, fromUpdate = false) {
  mediaFromUpdate = fromUpdate;
  screen = name;
  shell.dataset.screen = name;
  byId("home-menu").hidden = name !== "home";
  byId("panel").hidden = name !== "install";
  byId("update-panel").hidden = name !== "update";
  byId("back").hidden = name === "home";
  setLabel(byId("back"), fromUpdate ? "Terug naar Updaten" : "← Terug naar hoofdmenu");
  byId("maintenance-panel").hidden = !maintenanceTitles[name];
  for (const action of Object.keys(maintenanceTitles)) byId(action + "-form").hidden = name !== action;
  if (maintenanceTitles[name]) {
    setLabel(byId("maintenance-heading"), maintenanceTitles[name]);
    byId("maintenance-status").hidden = true;
  }
  byId("serial-key").value = "";
  byId("menu-error").hidden = true;
  synchronize();
  const focus = ({home: "open-install", install: "heading", update: "update-heading"})[name] || "maintenance-heading";
  byId(focus).focus();
}

byId("open-install").addEventListener("click", () => openScreen("install"));
byId("open-update").addEventListener("click", async () => {
  openScreen("update");
  if (!current.root) await refresh();
  if (screen !== "update") return;
  const candidates = current.candidates || [];
  const picker = byId("candidates");
  picker.length = 1;
  for (const path of candidates) picker.add(new Option(path, path));
  picker.hidden = byId("candidate-label").hidden = candidates.length < 2;
  const suggestion = current.preferred || (candidates.length === 1 ? candidates[0] : "") || (candidates.length === 0 && current.ready ? current.root : "");
  if (!locationField.value && suggestion) {
    locationField.value = suggestion;
    selectLocation(false);
  }
});
byId("back").addEventListener("click", () => openScreen(mediaFromUpdate ? "update" : "home"));
byId("update-media").addEventListener("click", () => {
  if (!verified) return;
  setDiscBindings(current.discImages || ["", ""]);
  byId("media-folder").value = verified.path;
  openScreen("media", true);
});

function setDiscBindings(paths) {
  [byId("bind-allied").value, byId("bind-soviet").value] = paths;
}

for (const name of Object.keys(maintenanceTitles)) {
  byId("open-" + name).addEventListener("click", async () => {
    openScreen(name);
    if (!current.root) await refresh();
    if (screen !== name) return;
    if (name === "media") setDiscBindings(current.discImages || ["", ""]);
    byId(name + "-folder").value = current.preferred || ((current.candidates?.length === 1) ? current.candidates[0] : "") || (current.ready ? current.root : "");
    synchronize();
  });
}

async function maintenance(action) {
  if (busy) return;
  busy = true;
  const status = byId("maintenance-status");
  status.hidden = true;
  synchronize();
  try {
    const message = await action();
    if (message) {
      status.textContent = message;
      status.hidden = false;
    }
  } catch (error) {
    setLabel(status, error.message);
    status.hidden = false;
  } finally {
    busy = false;
    synchronize();
  }
}

for (const button of document.querySelectorAll("[data-maintenance-picker]")) {
  button.addEventListener("click", () => maintenance(async () => {
    const selection = await request("pick?kind=installation&lang=" + languageMenu.value);
    if (selection) byId(button.dataset.maintenancePicker).value = selection.path;
  }));
}

async function bindDisc(slot, path) {
  const paths = await request("bind-disc", {slot, path});
  current.discImages = paths;
  if (slot !== 1) {
    snapshot = false;
    allied.value = paths[0];
  }
  if (slot !== 0) soviet.value = paths[1];
  setDiscBindings(paths);
}

for (const button of document.querySelectorAll("[data-bind-slot]")) {
  button.addEventListener("click", () => maintenance(async () => {
    const selection = await request("pick?kind=image&lang=" + languageMenu.value);
    if (selection) {
      await bindDisc(Number(button.dataset.bindSlot), selection.path);
      return translated("Imagepad opgeslagen.");
    }
  }));
}
byId("clear-bindings").addEventListener("click", () => maintenance(() => bindDisc(-1, "")));

byId("media-folder").addEventListener("input", synchronize);
byId("media-form").addEventListener("submit", event => {
  event.preventDefault();
  maintenance(async () => {
    const status = byId("maintenance-status");
    status.hidden = false;
    setLabel(status, "Cd-bestanden worden toegevoegd…");
    await request("add-cd-media", {path: byId("media-folder").value.trim()});
    await refresh();
    return translated("Cd-bestanden staan klaar. Start Red Alert 2 opnieuw.");
  });
});

byId("serial-form").addEventListener("submit", event => {
  event.preventDefault();
  maintenance(async () => {
    const field = byId("serial-key");
    const payload = {path: byId("serial-folder").value.trim(), serial: field.value};
    field.value = "";
    await request("assign-serial", payload);
    return translated("Serienummer lokaal opgeslagen. Start de bijgewerkte game om het te gebruiken.");
  });
});

byId("uninstall-form").addEventListener("submit", event => {
  event.preventDefault();
  maintenance(async () => {
    const path = byId("uninstall-folder").value.trim();
    const location = await request("location", {path});
    if (!window.confirm(translated("Deze Recomp-installatie volledig naar een herstelmap verplaatsen?") + "\n\n" + location.path)) return;
    const result = await request("uninstall", {path: location.path, confirmed: true});
    byId("uninstall-folder").value = "";
    clearLocation();
    locationField.value = "";
    await refresh();
    return translated("Installatie verplaatst naar") + " " + result.backup + (result.warning ? " · " + translated(result.warning) : "");
  });
});

byId("candidates").addEventListener("change", event => {
  if (!event.target.value) return;
  clearLocation();
  locationField.value = event.target.value;
  selectLocation(false);
});
const locationField = byId("location");
const updateStatus = byId("update-status");
let verified = null;
const displayFields = ["resolution", "supersampling", "filter", "window-mode"];
function clearLocation() {
  verified = null;
  byId("update-form").hidden = false;
  byId("location-intro").hidden = false;
  byId("placement-open").hidden = true;
  byId("placement-note").hidden = true;
  byId("backup-info").hidden = true;
  setLabel(byId("update-heading"),"Kies je gamelocatie");
  byId("backup-path").textContent = "";
  byId("maintenance").hidden = true;
  byId("advanced-display").open = false;
  byId("display-result").hidden = true;
  byId("update-log").hidden = true;
  for (const id of displayFields) byId(id).value = "";
}
let folderTimer;
let folderGeneration = 0;
let checkingFolder = false;
function checkingLabel() {
  setLabel(updateStatus, "Installatiemap controleren…");
  updateStatus.hidden = false;
}
locationField.addEventListener("input", () => {
  ++folderGeneration;
  clearTimeout(folderTimer);
  clearLocation();
  checkingFolder = Boolean(locationField.value.trim());
  if (checkingFolder) {
    checkingLabel();
    folderTimer = setTimeout(() => selectLocation(false), 400);
  } else {
    updateStatus.hidden = true;
  }
  synchronize();
});

async function selectLocation(browse, prompt = false) {
  if (busy || current.status === "running") return;
  clearTimeout(folderTimer);
  const generation = ++folderGeneration;
  checkingFolder = true;
  if (browse) busy = true;
  synchronize();
  try {
    if (browse) {
      const selection = await request("pick?kind=installation&lang=" + languageMenu.value);
      if (!selection) return;
      clearLocation();
      locationField.value = selection.path;
    }
    checkingLabel();
    const result = await request("location", {path: locationField.value.trim(), shortcutsOnly: prompt});
    if (generation !== folderGeneration) return;
    locationField.value = result.path;
    verified = result;
    byId("update-form").hidden = true;
    byId("location-intro").hidden = true;
    byId("selected-location").textContent = result.path;
    byId("filter").value = result.scale || "sharp";
    byId("lossless").hidden = !result.windowsHost;
    byId("profile-exe").textContent = result.windowsHost || "";
    setLabel(byId("update-heading"),"Bestaande installatie");
    byId("linked-game").hidden = !result.linkedGame;
    byId("linked-game").textContent = result.linkedGame ? "Game → " + result.linkedGame : "";
    byId("maintenance").hidden = false;
    setLabel(updateStatus, "Recomp-installatie gevonden.");
    setLabel(byId("patch-state"), result.conflict || (result.count ? "De update uit dit pakket is beschikbaar." : "De bronbestanden zijn actueel. Je kunt opnieuw bouwen."));
    setLabel(byId("yuri-status"), result.yuri ? "Yuri’s Revenge gevonden. Gebruik de officiële CnCNet-client voor online spelen." : "CnCNet vereist ook Yuri’s Revenge. De twee RA2-cd’s bevatten alleen het basisspel.");
    const options = result.placement;
    byId("placement-open").hidden = !(options && (options.destination || options.desktop || options.menu));
    byId("placement-note").hidden = !result.placementError;
    byId("placement-note").textContent = result.placementError || "";
    if (prompt && !result.conflict && (result.shortcuts?.desktop || result.shortcuts?.menu)) offerPlacement(result.shortcuts);
  } catch (error) {
    if (generation !== folderGeneration) return;
    clearLocation();
    setLabel(updateStatus, error.message);
  } finally {
    if (generation === folderGeneration) {
      updateStatus.hidden = !updateStatus.textContent;
      checkingFolder = false;
    }
    if (browse) busy = false;
    synchronize();
  }
}

const placementDialog = byId("placement-dialog");
let dialogPlacement;
function offerPlacement(options) {
  dialogPlacement = options;
  const destination = options.destination;
  setLabel(byId("placement-title"), destination ? "Naar de programmamap?" : "Snelkoppelingen toevoegen?");
  byId("copy-offer").hidden = !destination || options.existing;
  byId("existing-offer").hidden = !options.existing;
  byId("proposed-path").textContent = destination || verified.path;
  byId("shortcut-options").hidden = !options.desktop && !options.menu;
  byId("desktop-option").hidden = !options.desktop;
  byId("menu-option").hidden = !options.menu;
  byId("desktop-link").checked = Boolean(options.desktop);
  byId("menu-link").checked = Boolean(options.menu);
  byId("placement-status").hidden = true;
  setLabel(byId("placement-accept"), options.existing ? "Installatie gebruiken" : destination ? "Kopiëren en verdergaan" : "Snelkoppelingen opslaan");
  placementDialog.showModal();
}
byId("placement-open").addEventListener("click", () => offerPlacement(verified.placement));
byId("placement-cancel").addEventListener("click", () => placementDialog.close());
placementDialog.addEventListener("cancel", event => { if (busy) event.preventDefault(); });
byId("placement-accept").addEventListener("click", async () => {
  if (busy || !verified) return;
  const options = dialogPlacement;
  if (options.existing) {
    placementDialog.close();
    clearLocation();
    locationField.value = options.destination;
    await selectLocation(false);
    return;
  }
  busy = true;
  synchronize();
  byId("placement-status").hidden = false;
  setLabel(byId("placement-status"), options.destination ? "Bestanden worden gekopieerd…" : "Snelkoppelingen worden bijgewerkt…");
  try {
    const result = await request("placement", {
      path: verified.path, relocate: Boolean(options.destination),
      desktop: byId("desktop-link").checked, menu: byId("menu-link").checked
    });
    placementDialog.close();
    clearLocation();
    locationField.value = result.path;
    busy = false;
    await selectLocation(false, false);
    byId("placement-note").hidden = false;
    setLabel(byId("placement-note"), result.warning || (options.destination ? "Je werkt nu in de programmamap." : "Snelkoppelingen bijgewerkt."));
  } catch (error) {
    setLabel(byId("placement-status"), error.message);
  } finally {
    busy = false;
    synchronize();
  }
});

byId("change-location").addEventListener("click", () => {
  clearLocation();
  updateStatus.hidden = true;
  synchronize();
  locationField.focus();
  locationField.select();
});
byId("browse-location").addEventListener("click", () => selectLocation(true));
byId("update-form").addEventListener("submit", event => {
  event.preventDefault();
  selectLocation(false);
});

byId("ready-display").addEventListener("click", async () => {
  clearLocation();
  locationField.value = current.root;
  openScreen("update");
  await selectLocation(false);
  byId("advanced-display").open = true;
  byId("resolution").focus();
});
for (const id of displayFields) byId(id).addEventListener("change", synchronize);

byId("external-scale").addEventListener("click", () => {
  applyUpdate(true, true);
});

async function chooseBuildFolder(options) {
  if (!options?.destination) return "here";
  const dialog = byId("build-folder-dialog");
  setLabel(byId("build-folder-note"), options.existing
    ? "In deze programmamap staat al een installatie die je kunt bijwerken."
    : "Setup kopieert de installatie eerst naar de programmamap. Je huidige map blijft bewaard.");
  byId("build-folder-path").textContent = options.destination;
  dialog.returnValue = "cancel";
  const closed = new Promise(resolve => dialog.addEventListener("close", resolve, {once: true}));
  dialog.showModal();
  await closed;
  if (dialog.returnValue === "programs") return options.existing ? "existing" : "copy";
  return dialog.returnValue;
}

async function showBuild(state) {
  if (state.update && state.target !== verified?.path) {
    clearLocation();
    locationField.value = state.target;
    byId("selected-location").textContent = state.target;
  }
  render(state);
  busy = false;
  await refresh();
}

async function applyUpdate(displayOnly, external = false) {
  if (busy || checkingFolder || !verified || (!displayOnly && verified.conflict)) return;
  busy = true;
  synchronize();
  const status = byId(displayOnly ? "display-result" : "patch-state");
  status.hidden = false;
  try {
    const scale = byId("filter").value;
    const display = {path:verified.path, resolution:external ? "1280x720" : byId("resolution").value,
      supersampling:external ? "" : byId("supersampling").value,
      scale:external || scale === verified.scale ? "" : scale, window:external ? "0" : byId("window-mode").value, external};
    if (displayOnly) {
      const result = await request("display", display);
      if (external) {
        byId("filter").value = verified.scale;
      } else {
        verified.scale = scale;
      }
      byId("resolution").value = byId("supersampling").value = byId("window-mode").value = "";
      setLabel(status, external ? "Het venster is voorbereid. Open Lossless Scaling om je spelprofiel te kiezen." : "Beeldinstellingen opgeslagen. Start het spel opnieuw.");
      byId("backup-path").textContent = result.backup;
      byId("backup-info").hidden = !result.backup;
    } else {
      const placement = await chooseBuildFolder(verified.placement);
      if (placement === "cancel") return;
      if (placement === "copy") setLabel(status, "Installatie naar de programmamap kopiëren…");
      await showBuild(await request("update", {...display, placement, ...hdOptions(hdUpdate)}));
    }
  } catch (error) {
    setLabel(status,error.message);
  } finally {
    busy = false;
    synchronize();
  }
}
byId("save-display").addEventListener("click", () => applyUpdate(true));
byId("apply-update").addEventListener("click", () => applyUpdate(false));

function synchronize() {
  const running = current.status === "running";
  const ready = current.ready && !running;
  const block = running || busy;
  const disksEntered = (snapshot || allied.value.length > 0) && soviet.value.length > 0;
  byId("advanced-install").hidden = running && !current.log.length;
  sourceFields.hidden = running || ready || current.sourcesAvailable;
  sourceFields.disabled = busy;
  allied.readOnly = snapshot;
  form.querySelectorAll("[data-field=allied]").forEach(button => button.disabled = snapshot);
  byId("media-note").hidden = sourceFields.hidden;
  single.disabled = block;
  byId("patch-options").hidden = sourceFields.hidden || current.sourcesAvailable;
  byId("patch").disabled = block;
  form.querySelector("[data-kind=patch]").disabled = block;
  swap.hidden = sourceFields.hidden || !swapOpen;
  capture.hidden = snapshot;
  capture.disabled = block || !allied.value;
  byId("progress-box").hidden = !running;
  install.hidden = running || ready;
  install.disabled = block || (!disksEntered && !current.sourcesAvailable);
  exit.disabled = block;
  document.querySelectorAll("#home-menu button, #maintenance-panel button, #maintenance-panel input")
    .forEach(control => control.disabled = block);
  for (const id of ["placement-open","placement-cancel","placement-accept","shortcut-options"]) byId(id).disabled = block;
  byId("back").disabled = block;
  byId("change-location").disabled = block;
  byId("browse-location").disabled = block;
  byId("update-media").disabled = block || !verified;
  byId("apply-media").disabled = block || !current.discImages?.every(Boolean) || !byId("media-folder").value.trim();
  locationField.disabled = block;
  byId("candidates").disabled = block;
  byId("ready-display").hidden = !ready;
  byId("apply-update").disabled = block || checkingFolder || !verified || Boolean(verified.conflict);
  setLabel(byId("apply-update"), checkingFolder ? "Map controleren…" : (current.update && running ? "Wordt bijgewerkt…" : "Updaten"));
  byId("display-options").disabled = block;
  byId("external-scale").disabled = block;
  byId("save-display").disabled = block || !verified || !(byId("resolution").value || byId("supersampling").value || byId("window-mode").value || byId("filter").value !== verified.scale);
  play.hidden = !ready;
  play.disabled = busy;
  for (const view of hdViews) {
    view.source.disabled = view.browse.disabled = view.method.disabled = block;
    view.gpuInfo.hidden = view.method.value !== "vulkan";
    view.run.hidden = view.name === "install" ? !current.ready : !verified?.playable;
    view.run.disabled = block || view.method.value === "off";
    view.terrain.disabled = view.menu.disabled = block;
    view.previewRun.hidden = view.run.hidden;
    view.previewRun.disabled = block || !(view.terrain.checked || view.menu.checked);
  }
  rebuild.hidden = !ready;
  rebuild.disabled = busy;
  renderVisualPreviews(current);
}

function hdOptions(view) {
  return {hdSource: view.source.value.trim(), hdMethod: view.method.value,
    hdTerrain: view.terrain.checked, hdMenu: view.menu.checked};
}

function renderVisualPreviews(state) {
  const viewName = state.update ? "update" : "install";
  for (const view of hdViews) {
    const matches = view.name === viewName && (!state.update || byId("location").value === state.target);
    const results = matches && state.status === "done" ? state.visualPreviews || [] : [];
    const signature = JSON.stringify([results, state.target, state.startedAt, languageMenu.value]);
    if (view.results.dataset.signature === signature) continue;
    view.results.dataset.signature = signature;
    view.results.replaceChildren();
    view.results.hidden = results.length === 0;
    if (view.results.hidden) continue;
    view.details.open = view.previewDetails.open = true;
    if (results.some(result => !result.failed)) {
      const location = document.createElement("p");
      location.textContent = translated("Lokaal opgeslagen in hd-textures/visual-previews/.");
      view.results.append(location);
    }
    for (const result of results) {
      const item = document.createElement("section");
      const heading = document.createElement("h3");
      heading.textContent = translated({"urban-road": "Stadsweg", "dirt-road": "Zandweg", menu: "Hoofdmenu"}[result.id]);
      item.append(heading);
      if (result.reused || result.failed) {
        const status = document.createElement("p");
        status.textContent = translated(result.failed
          ? "Beeldproef kon niet worden gemaakt. Bekijk het logboek voor details."
          : "Bestaande beeldproef gebruikt");
        item.append(status);
      }
      if (!result.failed) {
        const grid = document.createElement("div");
        grid.className = "preview-grid";
        const variants = result.id === "menu"
          ? [["source", "Bronbeeld"], ["cpu-2x", "CPU-filter op 2×"], ["learned-2x", "Lichtgewicht filter op 2×"], ["edges", "Contourbeeld"]]
          : [["reference-2x", "Bronbeeld op 2×"], ["cpu-2x", "CPU-filter op 2×"], ["learned-2x", "Lichtgewicht filter op 2×"]];
        for (const [variant, label] of variants) {
          const link = document.createElement("a");
          link.href = "api/artwork-preview?" + new URLSearchParams({set: result.id, image: variant, job: state.startedAt});
          link.target = "_blank";
          link.rel = "noopener";
          const picture = document.createElement("img");
          picture.src = link.href;
          picture.alt = "";
          link.append(picture, translated(label));
          grid.append(link);
        }
        item.append(grid);
      }
      view.results.append(item);
    }
  }
}

function render(next) {
  if (!current.root && next.discImages) [allied.value, soviet.value] = next.discImages;
  current = next;
  const jobScreen = next.update ? "update" : "install";
  if (next.status === "running" && screen !== jobScreen) openScreen(jobScreen);
  if (next.update && (next.status === "running" || locationField.value === next.target)) {
    locationField.value = next.target;
    byId("maintenance").hidden = false;
    byId("update-log").hidden = !next.log.length;
    byId("update-output").textContent = next.log.join("\n");
    byId("backup-path").textContent = next.backup || "";
    byId("backup-info").hidden = !next.backup;
    if (!next.hdOnly) setLabel(byId("patch-state"), next.error || (next.status === "done" ? "Recomp is bijgewerkt en gebouwd." : next.caption));
    if (next.status === "error") {
      byId("advanced-display").open = true;
      byId("update-log").open = true;
    }
  }
  for (const view of hdViews) {
    const matches = view.name === jobScreen && (!next.update || locationField.value === next.target);
    let message = "";
    if (matches) {
      if (next.hdError) message = "HD-artwork afgebroken: " + next.hdError;
      else if (next.hdOutput) message = (next.hdReused ? "Bestaand HD-pakket gebruikt: " : next.hdFallback ? "HD-pakket met CPU-terugval opgeslagen in " : "HD-pakket opgeslagen in ") + next.hdOutput;
      else if (next.hdOnly && next.status === "running" && next.caption !== "Beeldproef voorbereiden") message = next.caption;
    }
    setLabel(view.status, message);
    view.status.hidden = !message;
    if (message) view.details.open = true;
    setLabel(view.previewStatus, matches && next.status === "running" && next.caption === "Beeldproef voorbereiden" ? next.caption : "");
    view.previewStatus.hidden = !view.previewStatus.textContent;
  }
  synchronize();
  const running = next.status === "running";
  const ready = next.ready && !running;

  setLabel(byId("heading"), ready ? "Klaar om te spelen" : running ? "Installatie bezig" : "Kies je cd’s");
  setLabel(byId("intro"), ready
    ? "Met F10 kies je tijdens het spelen je beeldfilter."
    : running
      ? "De eerste build kan enige tijd duren. Je kunt de voortgang hieronder volgen."
      : next.sourcesAvailable
        ? "De spelbestanden zijn ingelezen. Je kunt de installatie hervatten."
        : "Gebruik de originele Engelstalige cd’s of cd-images van Red Alert 2.");

  if (running) {
    const box = byId("progress-box");
    const slot = byId(jobScreen + "-progress-slot");
    if (box.parentElement !== slot) slot.append(box);
    setLabel(byId("phase"), next.progress ? (next.progress.kind === "lift" ? "Spelfuncties omzetten" : "Compileren") : next.caption);
    const seconds = Math.max(0, Math.floor(Date.now() / 1000) - next.startedAt);
    const minutes = Math.floor(seconds / 60);
    setLabel(byId("elapsed"), "Looptijd " + minutes + ":" + String(seconds % 60).padStart(2, "0"));
    const task = next.progress;
    const count = task ? task.percent + "% · " + task.done + "/" + task.total : "";
    let eta = "";
    const remaining = task?.seconds || 0;
    if (remaining > 0) {
      const minutes = remaining < 60 ? "<1" : "~" + Math.round(remaining / 60);
      eta = " · " + minutes + (languageMenu.value === "en" ? " min left" : " min resterend");
    } else if (task?.waitingSeconds) {
      const waited = task.waitingSeconds;
      const duration = Math.floor(waited / 60) + ":" + String(waited % 60).padStart(2, "0");
      eta = " · " + duration + " " + translated("geen nieuwe voortgang");
    } else if (task && task.done < task.total) {
      eta = " · " + translated("Resterende tijd bepalen…");
    }
    byId("count").textContent = count + eta;
    if (task) {
      progress.max = task.total;
      progress.value = task.done;
    } else {
      progress.removeAttribute("value");
    }
  }
  const details = byId("details");
  details.hidden = next.update || next.log.length === 0;
  const text = next.log.join("\n");
  if (log.textContent !== text) {
    const atBottom = log.scrollHeight - log.scrollTop <= log.clientHeight + 10;
    log.textContent = text;
    if (atBottom) log.scrollTop = log.scrollHeight;
  }
  notify(next.update ? "" : next.error || "");
  if (next.status === "error" && !details.hidden) {
    byId("advanced-install").open = true;
    details.open = true;
  }
}

async function refresh() {
  window.clearTimeout(timer);
  try {
    const state = await request("state");
    const finishedUpdate = current.update && current.status === "running" && state.status === "done";
    render(state);
    if (finishedUpdate && screen === "update" && !state.hdOnly && locationField.value === state.target) {
      await selectLocation(false, true);
      if (verified) render(state);
    }
    if (state.status === "running") timer = window.setTimeout(refresh, 700);
    else if (state.update && screen === "update" && !verified && locationField.value === state.target) {
      await selectLocation(false);
      if (verified) render(state);
    }
  } catch {
    notify("De verbinding met het installatieprogramma is verbroken.");
    timer = window.setTimeout(refresh, 1800);
  }
}

async function choose(button) {
  if (busy) return;
  busy = true;
  synchronize();
  notify("");
  try {
    const result = await request("pick?kind=" + button.dataset.kind + "&lang=" + languageMenu.value);
    if (result && button.dataset.kind === "image") {
      await bindDisc(button.dataset.field === "allied" ? 0 : 1, result.path);
    } else if (result) {
      byId(button.dataset.field).value = result.path;
    }
  } catch (error) {
    notify(error.message);
  } finally {
    busy = false;
    synchronize();
  }
}

async function build(reuse) {
  if (busy) return;
  busy = true;
  synchronize();
  notify("");
  try {
    let placement = "";
    if (reuse && current.candidates?.length) {
      const origin = await request("location", {path: current.root});
      placement = await chooseBuildFolder(origin.placement);
      if (placement === "cancel") return;
      if (placement === "copy") notify("Installatie naar de programmamap kopiëren…");
    }
    await showBuild(await request("build", {reuse, placement, useSnapshot: snapshot, discs: [allied.value, soviet.value],
      patch: byId("patch").value, ...hdOptions(hdInstall)}));
  } catch (error) {
    notify(error.message);
  } finally {
    busy = false;
    synchronize();
  }
}

form.addEventListener("submit", event => {
  event.preventDefault();
  if (!install.disabled) build(current.sourcesAvailable);
});

for (const button of form.querySelectorAll("[data-kind]")) {
  button.addEventListener("click", () => choose(button));
}
hdUpdate.browse.addEventListener("click", () => choose(hdUpdate.browse));
for (const view of hdViews) {
  view.source.addEventListener("input", synchronize);
  view.method.addEventListener("change", synchronize);
  for (const checkbox of [view.terrain, view.menu]) checkbox.addEventListener("change", synchronize);
  const prepareNow = async previewOnly => {
    if (busy) return;
    busy = true;
    synchronize();
    try {
      const options = hdOptions(view);
      if (previewOnly) options.hdMethod = "off";
      const next = await request("hd-assets", {path: view.name === "update" ? verified.path : "", ...options});
      render(next);
      await refresh();
    } catch (error) {
      const status = previewOnly ? view.previewStatus : view.status;
      setLabel(status, error.message);
      status.hidden = false;
    } finally {
      busy = false;
      synchronize();
    }
  };
  view.run.addEventListener("click", () => prepareNow(false));
  view.previewRun.addEventListener("click", () => prepareNow(true));
}
for (const field of [allied, soviet]) field.addEventListener("input", synchronize);

single.addEventListener("click", () => {
  swapOpen = !swapOpen;
  single.setAttribute("aria-expanded", String(swapOpen));
  synchronize();
});

capture.addEventListener("click", async () => {
  if (busy) return;
  busy = true;
  synchronize();
  setLabel(capture, "Cd 1 wordt ingelezen…");
  notify("");
  try {
    await request("capture", {path: allied.value});
    snapshot = true;
    allied.value = translated("Allied-cd ingelezen");
    setLabel(swapHint, "Plaats nu de Soviet-cd in hetzelfde station en selecteer het bij cd 2.");
    soviet.value = "";
  } catch (error) {
    notify(error.message);
  } finally {
    busy = false;
    setLabel(capture, "Lees cd 1 in");
    synchronize();
  }
});

rebuild.addEventListener("click", () => build(true));

play.addEventListener("click", async () => {
  if (busy) return;
  try {
    await request("play");
  } catch (error) {
    notify(error.message);
  }
});

exit.addEventListener("click", async () => {
  try {
    await request("close");
    window.clearTimeout(timer);
    window.clearInterval(keepAlive);
    openScreen("install");
    byId("back").hidden = true;
    setLabel(byId("heading"), "Installatieprogramma afgesloten");
    setLabel(byId("intro"), "Je kunt dit venster sluiten.");
    form.hidden = true;
    exit.disabled = true;
    window.close();
  } catch (error) {
    setLabel(byId("menu-error"), error.message);
    byId("menu-error").hidden = false;
  }
});

refresh();
