# Sistema Inteligente de Gerenciamento de Medicamentos para Idosos

Protótipo acadêmico com ESP32 que alerta os horários da medicação, detecta a abertura dos compartimentos e registra as retiradas.

**Autores:** Lyvia Batista Vieira Vilela e Sergio Alves Rodrigues Junior

## Funcionalidades
- Três compartimentos: manhã, tarde e noite
- Alerta com buzzer e LEDs
- Disco giratório movido por motor de passo
- Registro de retirada no horário, atrasada, não registrada ou fora do horário
- Painel no celular via Wi-Fi, com histórico e download em CSV

## Estrutura
| Arquivo | Conteúdo |
|---|---|
| `medicamentos/medicamentos.ino` | Código do ESP32, com o painel embutido |
| `index.html` | Painel em modo demonstração, com dados de exemplo |

## Componentes
- ESP32 DevKit (WROOM-32)
- RTC DS3231 e LCD 16x2 I2C
- 3 motores 28BYJ-48 com driver ULN2003
- 3 LEDs WS2812, 3 reed switches, 3 resistores de 10 kΩ e buzzer ativo
- Fonte externa de 5 V (2 A ou mais)

## Ligações
| Componente | Pinos do ESP32 |
|---|---|
| I2C (RTC e LCD) | SDA 21, SCL 22 |
| Motor manhã | 13, 14, 27, 26 |
| Motor tarde | 25, 33, 32, 23 |
| Motor noite | 19, 18, 5, 17 |
| Buzzer | 16 |
| LEDs WS2812 | 4 |
| Reed switches | 34, 35, 36 (VP) |

Cada reed switch fica entre o pino e o GND, com resistor de 10 kΩ entre o pino e 3V3. O GND da fonte dos motores deve ser ligado ao GND do ESP32. Se o LCD usar 5 V, coloque um conversor de nível lógico no I2C.

## Instalação
1. Na Arduino IDE, instale o suporte a placas **esp32**.
2. Instale as bibliotecas **RTClib**, **LiquidCrystal I2C** e **Adafruit NeoPixel**.
3. Troque a senha do Wi-Fi no início do código.
4. Selecione **ESP32 Dev Module** e envie `medicamentos.ino`.

## Como usar
1. Conecte o celular na rede **Medicamentos**.
2. Abra `http://192.168.4.1`.
3. Acerte a hora do aparelho.
4. Abasteça cada disco com 7 doses, deixe a divisória vazia na porta e toque em **Disco recarregado**.
5. Cadastre o medicamento e o horário, ative o alarme e salve.

## Limitações
- A abertura da porta não comprova que o remédio foi tomado.
- Não há sensor de posição do disco.
- O controle funciona somente perto do aparelho.
- O código ainda precisa ser compilado e testado na placa.

> Ferramenta de apoio. Não substitui orientação médica nem a supervisão de um cuidador.
