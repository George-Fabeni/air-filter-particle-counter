# Projeto completo — ESP32-C3 SuperMini

Fonte 12 V + conversor **LM2596** (5 V) + **DHT22/AM2302** + **PMS5003** + fan de 4 fios.

![esquema](esquema.png)

## Material
ESP32-C3 SuperMini, fonte de 12 V, módulo LM2596, DHT22 (AM2302), PMS5003, fan Arctic P14 Pro, multímetro e jumpers firmes (de preferência com os pinos soldados).

## Ligações finais
| De | Para | Observação |
|---|---|---|
| Fonte + | LM2596 IN+ e fio amarelo do fan | o fan **não** passa pelo LM2596 |
| Fonte − | LM2596 IN− e **GND comum** |  |
| LM2596 OUT+ (5,0 V) | pino 5V da ESP32-C3 SuperMini, PMS pino 1 (VCC) | só depois de ajustar para 5,0 V |
| LM2596 OUT− | GND comum |  |
| ESP32-C3 SuperMini: pino G | GND comum | todos os GND se encontram no mesmo ponto |
| DHT22 `+` | pino **3.3** (a ESP32 gera o 3,3 V) |  |
| DHT22 `-` | GND comum |  |
| DHT22 `OUT` | **GPIO4** |  |
| PMS5003 pino 2 (GND) | GND comum |  |
| PMS5003 pino 5 (TX) | **GPIO1** | pinos 3, 4, 6, 7 e 8 do PMS: sem ligação |
| Fan preto | GND comum |  |
| Fan azul (PWM) | **GPIO3** | 25 kHz |
| Fan verde (TACH) | **GPIO2** | tacômetro (opcional para o funcionamento) |

## Filtro do TACH (necessário neste fan)
O PWM de 25 kHz entra como ruído no fio do tacômetro. A solução final testada neste fan é **um capacitor 104 (100 nF) entre o fio do TACH e o GND**, na mesma fileira do fio verde do fan e do GPIO2. Não precisa de resistor: o pull-up interno da ESP32 (~45 kΩ) já forma o filtro. Funcionou com os fios do TACH e do PWM lado a lado; sem o capacitor, não funciona.
O capacitor **103 (10 nF)** também elimina o ruído, mas em velocidades altas (70 a 100 %) o rpm quase não variava e o barulho do fan aumentava; com o **104** o rpm acompanha bem o duty.
Alternativa testada: 20 kΩ ao 3,3 V + capacitor 104 ao GND.
O fan deste projeto dá **4 pulsos por volta** (`TACH_PULSES_PER_REV 4`) e 164 Hz = 2460 rpm a 100 %.
Sem o capacitor, ponha `TACH_VALID_DUTY 98.0f` no `config.h` (o rpm só vale com o fan em 100 %).
Teste isolado: pasta `04_teste_tach`.

## Programa
* IDE: placa **ESP32C3 Dev Module, USB CDC On Boot: Enabled, partição padrão (Default 4MB with spiffs)**. Monitor Serial a 115200 baud, com "Nova linha".
* Biblioteca: **DHT sensor library** (Adafruit) + **Adafruit Unified Sensor**.
* Comandos no Monitor Serial: `d` autoteste, `f` teste do fan (25/50/75/100 % por 6 s).


## Opções no `config.h`
* `USE_PMS`: `1` usa o PMS5003 e controla o fan pelo PM2.5; `0` roda sem o PMS (sensor em reparo), com o fan em 50% de segurança.
* `FAN_FIXED_DUTY`: tire as barras `//` para fixar o fan numa velocidade (ex.: 20 ou 30 %). Ignora o PM2.5 e a página web.
* Wi-Fi: com `WIFI_SSID` vazio, a ESP32 cria a rede **Purificador** (senha `purificador123`) e a página fica em `http://192.168.4.1`. Para usar a rede da sua casa, preencha `WIFI_SSID` e `WIFI_PASS`.
* A página mostra PM, temperatura, umidade, fan, filtro e gráficos. Os campos de pressão e gás do BME680 foram removidos.

## Regra do USB e do 5 V do LM2596
* **Nunca** deixe o USB e o 5 V do LM2596 ligados ao mesmo tempo no pino 5V da placa: as duas fontes ficariam ligadas uma na outra (na SuperMini o pino 5V é ligado direto ao USB).
* Para programar a placa: **desligue a fonte de 12 V** (ou tire o fio de 5 V do pino 5V), conecte o USB, envie o programa, tire o USB e **só depois** religue a fonte.
* Alternativa: um diodo Schottky 1N5819 entre o OUT+ do LM2596 (ânodo, lado sem faixa) e o pino 5V da placa (cátodo, lado da faixa) permite deixar os dois ligados. A placa passa a ver ~0,3 V a menos, o que é aceitável.

## Como medir tensão com o multímetro
1. Gire o seletor para **V com um traço reto (DC)**, escala de **20 V**.
2. Ponteira **preta** no conector **COM**, ponteira **vermelha** no conector **V/Ω**.
3. Em cada linha da tabela, encoste a ponteira **preta** no ponto indicado como "preta em" e a **vermelha** no ponto "vermelha em", nas partes metálicas dos pinos, sem encostar em dois pinos ao mesmo tempo (curto!).
4. Se aparecer um valor **negativo**, as ponteiras estão invertidas (o valor continua valendo).
5. Faça as medidas **com o programa rodando**, a menos que a tabela diga o contrário.

## Ordem de ligação e medidas (não pule etapas)

### Etapa A — Fonte e LM2596, **sem a placa** (só o conversor ligado à fonte)
| # | Vermelha em | Preta em | Esperado | Se for diferente |
|---|---|---|---|---|
| P1 | fio + da fonte | fio − da fonte | 11,5 a 13,5 V em vazio (fonte não regulada pode medir até ~15 V) | negativo = ponteiras invertidas. Muito acima de 15 V: a fonte não é de 12 V; não ligue o fan nem o conversor |
| P2 | OUT+ do LM2596 | OUT− do LM2596 | 5,00 V (4,95 a 5,10), **antes** de ligar a placa | outro valor: gire o trimpot devagar até acertar (veja o GUIA_LM2596.md) |
| P3 | IN+ do LM2596 | IN− do LM2596 | igual a P1 (diferença de até 0,2 V) | queda maior: fio ou conector ruim entre a fonte e o conversor |

Ajuste o trimpot do LM2596 até P2 = 5,00 V. Passo a passo em `00_fonte_LM2596/GUIA_LM2596.md`.

### Etapa B — Placa ligada ao 5 V do LM2596 (USB desconectado)
Desligue a fonte, ligue o 5 V e o GND do LM2596 ao pino 5V e ao G da placa e ligue o DHT22. Ligue a fonte.
| # | Vermelha em | Preta em | Esperado | Se for diferente |
|---|---|---|---|---|
| P4 | pino 5V da ESP32-C3 SuperMini | G da placa | 4,9 a 5,1 V, parecido com P2 (queda < 0,1 V) | queda grande: fios finos, mau contato ou carga em curto |
| P5 | pino 3.3 da ESP32-C3 SuperMini | G da placa | 3,2 a 3,4 V | 0 V ou 5 V: placa danificada ou ligação errada |
| P6 | `+` do DHT22 | `-` do DHT22 | 3,2 a 3,4 V (3,3 V) | diferente de P4/P5: fio ou contato ruim |
| P7 | `OUT` do DHT22 | `-` do DHT22 | próximo de P6 em repouso (nível alto) | ≈ 0 V fixo: DATA em curto ou sensor sem alimentação |

### Etapa C — PMS5003
Desligue a fonte, ligue o PMS (VCC no 5 V, GND, TX no GPIO1) e ligue a fonte de novo. A ventoinha interna do PMS deve girar.
| # | Vermelha em | Preta em | Esperado | Se for diferente |
|---|---|---|---|---|
| P8 | pino 1 (VCC) do PMS | pino 2 (GND) do PMS | 4,8 a 5,1 V | menor que 4,5 V: o sensor não liga direito |
| P9 | pino 5 (TX) do PMS | pino 2 (GND) do PMS | em média 3,0 a 3,3 V (oscila) | 0 V fixo: PMS sem energia/queimado, ou TX em curto |

### Etapa D — Fan
Desligue a fonte, ligue o fan (amarelo no 12 V, preto no GND comum, azul no GPIO3, verde no GPIO2) e ligue de novo.
| # | Vermelha em | Preta em | Esperado | Se for diferente |
|---|---|---|---|---|
| P10 | fio amarelo do fan | fio preto do fan | igual a P1 menos até 0,3 V, com o fan ligado | muito menor: fio fino, conector ruim ou fonte fraca |
| P11 | fio azul (PWM) do fan (GPIO3) | GND comum | média do PWM: 0,82 V (25 %), 1,65 V (50 %), 2,48 V (75 %), 3,30 V (100 %). Use o comando `f` (6 s por degrau) | fixo em 0 V ou no máximo: fio solto ou no pino errado |
| P12 | fio verde (TACH) do fan (GPIO2) | GND comum | perto de 3,3 V em repouso; com o fan girando a média fica menor e oscila | 0 V fixo: TACH em curto ou fan sem alimentação (com o filtro de 20 kΩ + 104 a leitura fica entre 2 e 3 V) |

O multímetro mostra uma **média aproximada** do PWM de 25 kHz (±10 %): serve para ver que o valor sobe com o duty, não como medida precisa.

## O que o Monitor Serial deve mostrar (a cada 5 s)
```
PM1=3 PM2.5=5 PM10=6 | T=24.6 C UR=57% | fan=26% 480rpm | filtro=0.0% | hora=sem | http://192.168.4.1
```
* Nos primeiros 30 s o PMS aquece e o fan fica em 50 %.
* Sem leitura do PMS: `PMS=sem sinal`, e o fan permanece em 50 %.
* Sem leitura do DHT22: `(DHT sem leitura)` aparece ao lado da temperatura. O fan continua funcionando, porque o DHT22 só registra temperatura e umidade.
* O autoteste (`d`) roda sozinho 25 s depois de ligar.

## Quando algo falhar
Volte ao teste isolado do componente (pastas `01_teste_dht22` e `02_teste_pms5003`) e, para o fan, ao `debug_fan` dos zips anteriores. Teste um de cada vez e compare as tensões das tabelas acima.
