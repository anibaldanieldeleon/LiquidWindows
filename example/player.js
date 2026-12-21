const audio = document.querySelector("audio");
const play = document.querySelector("#play");
const range = document.querySelector("input");
const [elapsed, total] = document.querySelectorAll("time");
const clock = seconds => Math.floor(seconds / 60) + ":" + String(Math.floor(seconds % 60)).padStart(2, "0");

function update() {
  if (!audio.duration) return;
  range.value = 100 * audio.currentTime / audio.duration;
  range.style.setProperty("--at", range.value + "%");
  elapsed.textContent = clock(audio.currentTime);
  total.textContent = clock(Math.round(audio.duration));
}

document.querySelector("#close").onclick = () => window.close();
play.onclick = () => audio.paused ? audio.play() : audio.pause();
audio.onplay = audio.onpause = () => {
  play.setAttribute("aria-label", audio.paused ? "Play" : "Pause");
  play.querySelector("path").setAttribute("d", audio.paused ? "M5 2L20 11L5 20Z" : "M4 3h5v16H4zM13 3h5v16h-5z");
};
range.oninput = () => {
  if (audio.duration) audio.currentTime = audio.duration * range.value / 100;
};
audio.ontimeupdate = audio.onloadedmetadata = update;
update();
