/*
  Sistema Inteligente de Gerenciamento de Medicamentos - ESP32 (DevKit WROOM-32)

  Controle por Wi-Fi:
    Rede:   Medicamentos
    Senha:  remedio123   (troquem antes de usar)
    Painel: http://192.168.4.1

  Bibliotecas (Gerenciador de Bibliotecas da Arduino IDE):
    - RTClib (Adafruit)
    - LiquidCrystal I2C (Frank de Brabander)
    - Adafruit NeoPixel

  LIGACOES
    I2C (RTC DS3231 e LCD 16x2) : SDA=21  SCL=22
    Motor Manha (ULN2003 IN1-4) : 13, 14, 27, 26
    Motor Tarde (ULN2003 IN1-4) : 25, 33, 32, 23
    Motor Noite (ULN2003 IN1-4) : 19, 18, 5, 17
    Buzzer ativo                : 16
    3 LEDs WS2812 em serie      : 4
    Reed switch das portas      : 34, 35, 36(VP)
      Cada um: reed entre o pino e o GND + resistor de 10k entre o pino e 3V3.
      Porta fechada (ima perto) = LOW. Porta aberta = HIGH.

  Motores em fonte 5V externa (2A ou mais), com GND ligado ao GND do ESP32.

  LEDs:
    vermelho fixo     = fora do horario
    verde piscando    = hora de tomar
    vermelho piscando = atrasado
    verde fixo        = porta aberta registrada hoje
*/

#include <WiFi.h>
#include <WebServer.h>
#include <Preferences.h>
#include <Wire.h>
#include <RTClib.h>
#include <LiquidCrystal_I2C.h>
#include <Adafruit_NeoPixel.h>

// ---------------- CONFIGURACAO ----------------
const char* WIFI_NOME  = "Medicamentos";
const char* WIFI_SENHA = "remedio123";          // minimo 8 caracteres

const int N = 3;
const char* PERIODO[N] = {"Manha", "Tarde", "Noite"};

const int PINO_MOTOR[N][4] = {{13, 14, 27, 26}, {25, 33, 32, 23}, {19, 18, 5, 17}};
const int PINO_PORTA[N]    = {34, 35, 36};
const int PINO_BUZZER = 16;
const int PINO_LEDS   = 4;

const int DIVISOES = 8;                 // divisorias do disco
const int DOSES_POR_CARGA = DIVISOES - 1; // 1 divisoria comeca vazia, na porta
const int PASSOS_VOLTA = 4096;          // 28BYJ-48 em meio passo
const int SENTIDO = 1;                  // troque para -1 se girar ao contrario

const uint32_t TOLERANCIA_S = 15 * 60;  // depois disso: atrasada
const uint32_t LIMITE_S     = 60 * 60;  // depois disso: nao registrada

// ---------------- DADOS ----------------
struct Compartimento {
  char     nome[32];
  uint8_t  hora, minuto;
  bool     ativo;
  uint8_t  restantes;   // doses que ainda ha no disco
  uint32_t ultimoDia;   // dia em que o alarme ja disparou
  uint32_t pendente;    // horario previsto da dose em aberto (0 = nenhuma)
  uint32_t retiradaDia; // dia da ultima retirada registrada
};

enum Tipo : uint8_t { NO_HORARIO, ATRASADA, NAO_REGISTRADA, FORA_HORARIO, SEM_DOSE };
const char* NOME_TIPO[] = {"No horário", "Atrasada", "Não registrada",
                           "Aberta fora do horário", "Disco vazio - recarregar"};

struct Evento { uint32_t quando; uint8_t comp; uint8_t tipo; };
const int MAX_EVENTOS = 60;

Compartimento comp[N];
Evento eventos[MAX_EVENTOS];
int totalEventos = 0;

RTC_DS3231 rtc;
LiquidCrystal_I2C lcd(0x27, 16, 2);     // se nao aparecer nada, testem 0x3F
Adafruit_NeoPixel leds(N, PINO_LEDS, NEO_GRB + NEO_KHZ800);
WebServer server(80);
Preferences prefs;

bool rtcOk = false;
bool horaValida = false;
bool silenciado = false;
int  fase[N] = {0, 0, 0};
bool portaAberta[N];
bool leituraAnterior[N];
uint32_t mudouEm[N];

// ---------------- MEMORIA ----------------
void salvarCompartimentos() { prefs.putBytes("comp", comp, sizeof(comp)); }

void salvarEventos() {
  prefs.putBytes("eventos", eventos, sizeof(eventos));
  prefs.putInt("total", totalEventos);
}

void carregar() {
  if (prefs.getBytesLength("comp") == sizeof(comp)) {
    prefs.getBytes("comp", comp, sizeof(comp));
  } else {
    const uint8_t horas[N] = {8, 14, 20};
    for (int i = 0; i < N; i++) {
      comp[i] = Compartimento{};
      strlcpy(comp[i].nome, "Sem nome", sizeof(comp[i].nome));
      comp[i].hora = horas[i];
      comp[i].ativo = false;            // so ativa depois de conferido no painel
    }
    salvarCompartimentos();
  }
  if (prefs.getBytesLength("eventos") == sizeof(eventos)) {
    prefs.getBytes("eventos", eventos, sizeof(eventos));
    totalEventos = constrain(prefs.getInt("total", 0), 0, MAX_EVENTOS);
  }
}

void registrar(int c, Tipo t, uint32_t quando) {
  if (totalEventos == MAX_EVENTOS) {    // descarta o mais antigo
    memmove(eventos, eventos + 1, sizeof(Evento) * (MAX_EVENTOS - 1));
    totalEventos--;
  }
  eventos[totalEventos++] = {quando, (uint8_t)c, (uint8_t)t};
  salvarEventos();
  Serial.printf("EVENTO;%lu;%s;%s\n", (unsigned long)quando, PERIODO[c], NOME_TIPO[t]);
}

// ---------------- MOTOR ----------------
void girar(int c, int passos) {
  static const uint8_t SEQ[8] = {0b0001, 0b0011, 0b0010, 0b0110,
                                 0b0100, 0b1100, 0b1000, 0b1001};
  int dir = (passos >= 0 ? 1 : -1) * SENTIDO;
  for (int p = 0; p < abs(passos); p++) {
    fase[c] = (fase[c] + dir + 8) % 8;
    for (int b = 0; b < 4; b++) digitalWrite(PINO_MOTOR[c][b], (SEQ[fase[c]] >> b) & 1);
    delayMicroseconds(1200);
    if (p % 64 == 0) yield();
  }
  for (int b = 0; b < 4; b++) digitalWrite(PINO_MOTOR[c][b], LOW); // nao esquenta
}

// ---------------- AGENDA ----------------
uint32_t diaDe(uint32_t t) { return t / 86400UL; }

uint32_t horarioDeHoje(const DateTime& agora, int c) {
  return DateTime(agora.year(), agora.month(), agora.day(),
                  comp[c].hora, comp[c].minuto, 0).unixtime();
}

void verificarAgenda(const DateTime& agora) {
  uint32_t t = agora.unixtime();
  for (int i = 0; i < N; i++) {
    Compartimento& c = comp[i];

    if (c.pendente && t >= c.pendente + LIMITE_S) {
      registrar(i, NAO_REGISTRADA, c.pendente);
      c.pendente = 0;
      salvarCompartimentos();
    }

    if (!c.ativo || c.ultimoDia == diaDe(t)) continue;
    uint32_t previsto = horarioDeHoje(agora, i);
    if (t < previsto) continue;

    c.ultimoDia = diaDe(t);             // grava antes de girar: nunca repete no dia
    if (t >= previsto + LIMITE_S) {     // aparelho estava desligado
      salvarCompartimentos();
      registrar(i, NAO_REGISTRADA, previsto);
    } else if (c.restantes == 0) {
      salvarCompartimentos();
      registrar(i, SEM_DOSE, t);
    } else {
      c.restantes--;
      c.pendente = previsto;
      silenciado = false;
      salvarCompartimentos();
      girar(i, PASSOS_VOLTA / DIVISOES);
    }
  }
}

void aoAbrirPorta(int i) {
  if (!horaValida) return;
  uint32_t t = rtc.now().unixtime();
  Compartimento& c = comp[i];
  if (c.pendente) {
    registrar(i, (t <= c.pendente + TOLERANCIA_S) ? NO_HORARIO : ATRASADA, t);
    c.pendente = 0;
    c.retiradaDia = diaDe(t);
    salvarCompartimentos();
  } else {
    registrar(i, FORA_HORARIO, t);
  }
}

void verificarPortas() {
  for (int i = 0; i < N; i++) {
    bool leitura = digitalRead(PINO_PORTA[i]) == HIGH;
    if (leitura != leituraAnterior[i]) {
      leituraAnterior[i] = leitura;
      mudouEm[i] = millis();
    }
    if (millis() - mudouEm[i] > 60 && leitura != portaAberta[i]) {
      portaAberta[i] = leitura;
      if (leitura) aoAbrirPorta(i);
    }
  }
}

// ---------------- ALERTAS ----------------
void atualizarAlertas() {
  bool pisca = (millis() / 500) % 2;
  bool tocar = false;
  uint32_t t = horaValida ? rtc.now().unixtime() : 0;

  for (int i = 0; i < N; i++) {
    uint32_t cor = leds.Color(60, 0, 0);
    if (comp[i].pendente) {
      tocar = true;
      bool atrasado = t > comp[i].pendente + TOLERANCIA_S;
      cor = !pisca ? 0 : (atrasado ? leds.Color(120, 0, 0) : leds.Color(0, 120, 0));
    } else if (horaValida && comp[i].retiradaDia == diaDe(t)) {
      cor = leds.Color(0, 60, 0);
    }
    leds.setPixelColor(i, cor);
  }
  leds.show();
  digitalWrite(PINO_BUZZER, tocar && !silenciado && (millis() % 2000 < 400));
}

void atualizarLCD() {
  char l1[17], l2[17];
  if (!horaValida) {
    snprintf(l1, sizeof(l1), "Ajuste a hora");
    snprintf(l2, sizeof(l2), "192.168.4.1");
  } else {
    DateTime a = rtc.now();
    snprintf(l1, sizeof(l1), "%02d/%02d    %02d:%02d", a.day(), a.month(), a.hour(), a.minute());
    snprintf(l2, sizeof(l2), "Wifi: painel ok");
    for (int i = 0; i < N; i++) {
      if (comp[i].pendente) { snprintf(l2, sizeof(l2), "TOMAR: %s", PERIODO[i]); break; }
      if (comp[i].ativo && comp[i].restantes == 0) snprintf(l2, sizeof(l2), "Recarregar %s", PERIODO[i]);
    }
  }
  char linha[17];
  lcd.setCursor(0, 0); snprintf(linha, sizeof(linha), "%-16s", l1); lcd.print(linha);
  lcd.setCursor(0, 1); snprintf(linha, sizeof(linha), "%-16s", l2); lcd.print(linha);
}

// ---------------- PAGINA WEB ----------------
const char PAGINA[] PROGMEM = R"HTML(
<!doctype html><html lang="pt-BR"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Medicamentos</title>
<style>
*{box-sizing:border-box}
body{font-family:system-ui,sans-serif;font-size:18px;margin:0 auto;max-width:560px;padding:16px;background:#eef2f5;color:#14212b}
h1{font-size:23px;margin:0}h2{font-size:20px;margin:22px 0 10px}
.card{background:#fff;border-radius:14px;padding:14px;margin-bottom:12px}
.dose{border-left:10px solid #9aa7b1}
.dose.ok{border-color:#1b873f}.dose.tarde{border-color:#c77700}.dose.agora{border-color:#1565c0;background:#e8f1fd}.dose.perdida{border-color:#c62828}
.topo{display:flex;justify-content:space-between;gap:8px;font-weight:700}
.estado{font-size:21px;font-weight:700;margin-top:8px}
small,.sub{color:#546370;font-size:15px}
button,input{font:inherit;padding:11px;border-radius:9px;border:1px solid #9aa7b1}
button{background:#1565c0;border:0;color:#fff;margin:4px 4px 0 0}
button.leve{background:#dfe6ec;color:#14212b}
input[type=text],input[type=time]{width:100%;margin:4px 0 10px;background:#fff}
summary{cursor:pointer;padding:6px 0;font-weight:700}
.nums{display:grid;grid-template-columns:1fr 1fr;gap:8px}
.nums div{background:#fff;border-radius:12px;padding:10px;text-align:center;font-size:15px}
.nums b{display:block;font-size:28px}
table{width:100%;border-collapse:collapse;font-size:15px}td{padding:7px 4px;border-bottom:1px solid #dde3e8}
#aviso{display:none;background:#fff3cd;border-radius:10px;padding:10px;margin-top:10px;font-size:15px}
:root{color-scheme:light}
button{width:100%;min-height:52px;margin:8px 0 0;touch-action:manipulation}
input[type=text],input[type=time]{min-height:50px;color:#14212b}
input[type=checkbox]{width:26px;height:26px;vertical-align:middle}
summary{min-height:44px;padding:10px 0}
#msg{display:none;position:fixed;left:16px;right:16px;bottom:16px;max-width:528px;margin:auto;background:#14212b;color:#fff;border-radius:12px;padding:14px;text-align:center}
</style></head><body>
<h1>Controle de Medicamentos</h1>
<div class="sub" id="relogio">Conectando...</div>
<div id="aviso"></div>
<h2>Doses de hoje</h2>
<div id="hoje"></div>
<button onclick="enviar('/api/silenciar')">Silenciar alarme</button>
<h2>Resumo do histórico</h2>
<div class="nums" id="resumo"></div>
<h2>Histórico</h2>
<div class="card"><table id="hist"></table>
<button class="leve" onclick="baixar()">Baixar planilha (CSV)</button>
<button class="leve" onclick="confirmar(this,()=>enviar('/api/limpar'))">Apagar histórico</button></div>
<h2>Configuração</h2>
<div id="config"></div>
<button class="leve" onclick="acertar()">Acertar hora do aparelho</button>
<p><small>A retirada é detectada pela abertura da porta. Isso não comprova que o remédio foi tomado.</small></p>
<div id="msg" role="status"></div>
<script>
const $=id=>document.getElementById(id);
const DEMO=location.protocol!=='http:'; // o ESP32 serve em http
let tempoMsg;
function mensagem(t){$('msg').textContent=t;$('msg').style.display='block';clearTimeout(tempoMsg);tempoMsg=setTimeout(()=>$('msg').style.display='none',3500)}
// Pede um segundo toque para confirmar
function confirmar(b,acao){
  if(b.dataset.texto){b.textContent=b.dataset.texto;delete b.dataset.texto;acao();return}
  b.dataset.texto=b.textContent;b.textContent='Toque de novo para confirmar';
  setTimeout(()=>{if(b.dataset.texto){b.textContent=b.dataset.texto;delete b.dataset.texto}},4000);
}
function simular(url,p){
  const c=dados.comps[p&&p.c];
  if(url==='/api/salvar'){c.nome=p.nome;c.horario=p.horario;c.ativo=p.ativo===1}
  if(url==='/api/recarregar')c.restantes=7;
  if(url==='/api/limpar')dados.eventos=[];
  mensagem(url==='/api/salvar'?'Salvo (demonstração)':'Feito (demonstração)');
  desenhar();
}
function simularRetirada(i){
  const c=dados.comps[i],hora=dados.agora.slice(11);
  c.pendente=false;
  dados.eventos.push({quando:dados.agora,periodo:c.periodo,tipo:0,texto:'No horário'});
  mensagem('Porta aberta: retirada registrada às '+hora);desenhar();
}
const NOMES=['Manhã','Tarde','Noite'];
let dados=null, montado=false;

// Dados de exemplo, usados só quando o arquivo é aberto fora do ESP32
const exemplo={horaValida:true,agora:'02/12/2026 14:05',comps:[
 {periodo:'Manha',nome:'Remédio A (exemplo)',horario:'08:00',ativo:true,restantes:5,pendente:false,aberta:false},
 {periodo:'Tarde',nome:'Remédio B (exemplo)',horario:'14:00',ativo:true,restantes:5,pendente:true,aberta:false},
 {periodo:'Noite',nome:'Remédio C (exemplo)',horario:'20:00',ativo:true,restantes:6,pendente:false,aberta:false}],
 eventos:[{quando:'01/12/2026 20:00',periodo:'Noite',tipo:2,texto:'Não registrada'},
 {quando:'02/12/2026 08:04',periodo:'Manha',tipo:0,texto:'No horário'}]};

function el(tag,texto,classe){const e=document.createElement(tag);if(texto!=null)e.textContent=texto;if(classe)e.className=classe;return e}

function situacao(c){
  const hoje=dados.agora.slice(0,10);
  if(!dados.horaValida) return ['','Hora não ajustada'];
  if(c.pendente) return ['agora','⏰ Está na hora: retirar agora'];
  const ev=dados.eventos.filter(e=>e.periodo===c.periodo&&e.quando.startsWith(hoje)&&e.tipo<3).pop();
  if(ev){
    const h=ev.quando.slice(11);
    if(ev.tipo===0) return ['ok','✔ Retirada às '+h];
    if(ev.tipo===1) return ['tarde','✔ Retirada com atraso às '+h];
    return ['perdida','✖ Não registrada'];
  }
  if(!c.ativo) return ['','Alarme desligado'];
  if(c.restantes===0) return ['perdida','Disco vazio: recarregar'];
  if(c.horario>dados.agora.slice(11)) return ['','Aguardando o horário'];
  return ['','Sem registro hoje'];
}

function montarConfig(){
  dados.comps.forEach((c,i)=>{
    const d=el('details',null,'card');
    d.innerHTML=`<summary>${NOMES[i]}</summary>
    <label>Medicamento<input type="text" id="n${i}" maxlength="30"></label>
    <label>Horário<input type="time" id="h${i}"></label>
    <label><input type="checkbox" id="a${i}"> Alarme ativo</label><br>
    <button onclick="salvar(${i})">Salvar</button>
    <button class="leve" onclick="confirmar(this,()=>enviar('/api/recarregar',{c:${i}}))">Disco recarregado (divisória vazia na porta)</button><br>
    <button class="leve" onclick="enviar('/api/ajustar',{c:${i},p:16})">Ajustar disco +</button>
    <button class="leve" onclick="enviar('/api/ajustar',{c:${i},p:-16})">Ajustar disco −</button>`;
    $('config').appendChild(d);
    $('n'+i).value=c.nome;$('h'+i).value=c.horario;$('a'+i).checked=c.ativo;
  });
  montado=true;
}

function desenhar(){
  $('relogio').textContent=dados.horaValida?'Aparelho: '+dados.agora:'Ajuste a hora do aparelho';
  $('hoje').replaceChildren(...dados.comps.map((c,i)=>{
    const [classe,texto]=situacao(c);
    const card=el('div',null,'card dose '+classe), topo=el('div',null,'topo');
    topo.append(el('span',NOMES[i]),el('span',c.horario));
    card.append(topo,el('div',c.nome),el('div',texto,'estado'),
      el('small','Doses no disco: '+c.restantes+(c.aberta?' · porta aberta':'')));
    if(DEMO&&c.pendente){const b=el('button','Simular abertura da porta');b.onclick=()=>simularRetirada(i);card.append(b)}
    return card;
  }));
  const cont=[0,0,0,0,0];
  $('hist').replaceChildren();
  dados.eventos.slice().reverse().forEach(e=>{
    cont[e.tipo]++;
    const tr=$('hist').insertRow();
    [e.quando,NOMES[['Manha','Tarde','Noite'].indexOf(e.periodo)],e.texto].forEach(v=>tr.insertCell().textContent=v);
  });
  if(!dados.eventos.length) $('hist').insertRow().insertCell().textContent='Nenhum registro ainda';
  $('resumo').replaceChildren(...['No horário','Atrasadas','Não registradas','Fora do horário'].map((t,i)=>{
    const d=el('div');d.append(el('b',cont[i]),t);return d;
  }));
  if(!montado) montarConfig();
}

function avisar(t){$('aviso').textContent=t;$('aviso').style.display=t?'block':'none'}

async function atualizar(){
  try{
    dados=DEMO?exemplo:await (await fetch('/api/status',{cache:'no-store'})).json();
    avisar(DEMO?'Modo demonstração: dados de exemplo, sem ligação com o aparelho.':'');
    desenhar();
  }catch(e){avisar('Sem conexão com o aparelho. As informações na tela podem estar desatualizadas.')}
}
async function enviar(url,corpo){
  if(DEMO) return simular(url,corpo);
  try{
    const r=await fetch(url,{method:'POST',body:new URLSearchParams(corpo||{})});
    mensagem(r.ok?'Feito!':await r.text());
  }catch(e){mensagem('Não foi possível falar com o aparelho.')}
  atualizar();
}
function salvar(i){enviar('/api/salvar',{c:i,nome:$('n'+i).value,horario:$('h'+i).value,ativo:$('a'+i).checked?1:0})}
function acertar(){
  const d=new Date();
  enviar('/api/hora',{a:d.getFullYear(),m:d.getMonth()+1,d:d.getDate(),h:d.getHours(),n:d.getMinutes(),s:d.getSeconds()});
}
function baixar(){
  if(!dados) return;
  if(DEMO) return mensagem('O download funciona no painel do aparelho');
  const csv='﻿Data e hora;Periodo;Situacao\n'+dados.eventos.map(e=>[e.quando,e.periodo,e.texto].join(';')).join('\n');
  const a=el('a');a.href=URL.createObjectURL(new Blob([csv],{type:'text/csv'}));a.download='historico.csv';a.click();
}
atualizar();setInterval(atualizar,3000);
</script></body></html>
)HTML";

// ---------------- API ----------------
String dataTexto(uint32_t t) {
  DateTime d(t);
  char b[20];
  snprintf(b, sizeof(b), "%02d/%02d/%04d %02d:%02d", d.day(), d.month(), d.year(), d.hour(), d.minute());
  return String(b);
}

void apiStatus() {
  String j = "{\"horaValida\":";
  j += horaValida ? "true" : "false";
  j += ",\"agora\":\"" + (horaValida ? dataTexto(rtc.now().unixtime()) : String("")) + "\",\"comps\":[";
  for (int i = 0; i < N; i++) {
    char h[6];
    snprintf(h, sizeof(h), "%02d:%02d", comp[i].hora, comp[i].minuto);
    if (i) j += ",";
    j += "{\"periodo\":\"" + String(PERIODO[i]) + "\",\"nome\":\"" + String(comp[i].nome) +
         "\",\"horario\":\"" + h + "\",\"ativo\":" + (comp[i].ativo ? "true" : "false") +
         ",\"restantes\":" + String(comp[i].restantes) +
         ",\"pendente\":" + (comp[i].pendente ? "true" : "false") +
         ",\"aberta\":" + (portaAberta[i] ? "true" : "false") + "}";
  }
  j += "],\"eventos\":[";
  for (int k = 0; k < totalEventos; k++) {
    if (k) j += ",";
    j += "{\"quando\":\"" + dataTexto(eventos[k].quando) + "\",\"periodo\":\"" + PERIODO[eventos[k].comp] +
         "\",\"tipo\":" + String(eventos[k].tipo) + ",\"texto\":\"" + NOME_TIPO[eventos[k].tipo] + "\"}";
  }
  j += "]}";
  server.send(200, "application/json", j);
}

int compartimentoDoPedido() {
  if (!server.hasArg("c")) return -1;
  int c = server.arg("c").toInt();
  return (c >= 0 && c < N) ? c : -1;
}

void ok() { server.send(200, "text/plain", "ok"); }
void erro(const char* m) { server.send(400, "text/plain", m); }

void apiSalvar() {
  int i = compartimentoDoPedido();
  String h = server.arg("horario");
  if (i < 0 || h.length() != 5) return erro("Preencha o horario");
  int hora = h.substring(0, 2).toInt(), minuto = h.substring(3).toInt();
  if (hora < 0 || hora > 23 || minuto < 0 || minuto > 59) return erro("Horario invalido");

  String nome = server.arg("nome");
  nome.replace("\"", "");
  nome.replace("\\", "");
  for (unsigned k = 0; k < nome.length(); k++)
    if ((uint8_t)nome[k] < 32) nome.setCharAt(k, ' ');

  Compartimento& c = comp[i];
  bool ativo = server.arg("ativo") == "1";
  bool mudou = hora != c.hora || minuto != c.minuto || ativo != c.ativo;
  strlcpy(c.nome, nome.c_str(), sizeof(c.nome));
  c.hora = hora;
  c.minuto = minuto;
  c.ativo = ativo;
  if (!ativo) c.pendente = 0;
  // Horario que ja passou hoje so vale a partir de amanha
  if (mudou && horaValida) {
    DateTime agora = rtc.now();
    if (horarioDeHoje(agora, i) <= agora.unixtime()) c.ultimoDia = diaDe(agora.unixtime());
  }
  salvarCompartimentos();
  ok();
}

void apiHora() {
  if (!rtcOk) return erro("RTC nao encontrado");
  int a = server.arg("a").toInt(), m = server.arg("m").toInt(), d = server.arg("d").toInt();
  if (a < 2024 || a > 2099 || m < 1 || m > 12 || d < 1 || d > 31) return erro("Data invalida");
  rtc.adjust(DateTime(a, m, d, server.arg("h").toInt(), server.arg("n").toInt(), server.arg("s").toInt()));
  horaValida = true;
  ok();
}

void apiRecarregar() {
  int i = compartimentoDoPedido();
  if (i < 0) return erro("Compartimento invalido");
  comp[i].restantes = DOSES_POR_CARGA;
  salvarCompartimentos();
  ok();
}

void apiAjustar() {            // alinhamento fino do disco
  int i = compartimentoDoPedido();
  if (i < 0) return erro("Compartimento invalido");
  girar(i, constrain((int)server.arg("p").toInt(), -64, 64));
  ok();
}

// ---------------- INICIO ----------------
void setup() {
  Serial.begin(115200);

  for (int i = 0; i < N; i++) {
    for (int b = 0; b < 4; b++) pinMode(PINO_MOTOR[i][b], OUTPUT);
    pinMode(PINO_PORTA[i], INPUT);
    portaAberta[i] = leituraAnterior[i] = digitalRead(PINO_PORTA[i]) == HIGH;
  }
  pinMode(PINO_BUZZER, OUTPUT);
  leds.begin();

  Wire.begin(21, 22);
  lcd.init();
  lcd.backlight();
  rtcOk = rtc.begin();
  horaValida = rtcOk && !rtc.lostPower();

  prefs.begin("remedios", false);
  carregar();

  WiFi.mode(WIFI_AP);
  WiFi.softAP(WIFI_NOME, WIFI_SENHA);

  server.on("/", HTTP_GET, []() { server.send_P(200, "text/html; charset=utf-8", PAGINA); });
  server.on("/api/status", HTTP_GET, apiStatus);
  server.on("/api/salvar", HTTP_POST, apiSalvar);
  server.on("/api/hora", HTTP_POST, apiHora);
  server.on("/api/recarregar", HTTP_POST, apiRecarregar);
  server.on("/api/ajustar", HTTP_POST, apiAjustar);
  server.on("/api/silenciar", HTTP_POST, []() { silenciado = true; ok(); });
  server.on("/api/limpar", HTTP_POST, []() { totalEventos = 0; salvarEventos(); ok(); });
  server.begin();

  Serial.print("Painel em http://");
  Serial.println(WiFi.softAPIP());
}

void loop() {
  server.handleClient();
  verificarPortas();

  static uint32_t ultimoSegundo = 0;
  if (millis() - ultimoSegundo >= 1000) {
    ultimoSegundo = millis();
    if (horaValida) verificarAgenda(rtc.now());
    atualizarLCD();
  }

  static uint32_t ultimoAlerta = 0;
  if (millis() - ultimoAlerta >= 100) {
    ultimoAlerta = millis();
    atualizarAlertas();
  }
}
