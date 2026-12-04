# LiteHD2-revival

Firmware alternativo para o receptor **Tocomsat Duplo Lite HD2**, que transforma
o aparelho em uma caixa de IPTV usando a sua própria assinatura (protocolo
Xtream Codes). A ideia é simples: esses aparelhos pararam de funcionar quando o
serviço original saiu do ar, e não precisam virar lixo eletrônico.

*English summary at the end.*

> **Estado: em desenvolvimento.** Ainda não há imagem pronta para instalar.
> Esta página será atualizada quando a primeira versão for publicada.

![Menu principal](docs/menu.jpg)

| TV ao vivo | Filmes |
|---|---|
| ![TV ao vivo](docs/tv.jpg) | ![Filmes](docs/filmes.jpg) |

## O que funciona

- TV ao vivo com categorias, troca de canal com CH+/CH-
- Filmes e séries (temporadas, episódios, capas)
- O aparelho liga direto na TV ao vivo
- Tela de configuração do provedor no próprio aparelho (servidor, usuário,
  senha), ou importação por um arquivo `iptv.txt` em um pendrive
- Não precisa de servidor intermediário nem do chip SIM original

## O que você precisa

- Um Tocomsat Duplo Lite HD2 com o firmware original (acredito que o `LITE_HD2_1.80` seja um dos últimos)
- Uma assinatura de IPTV compatível com Xtream Codes. **Este projeto não
  fornece canais, listas nem contas.**
- Um pendrive FAT32 para a primeira instalação

## Limitações conhecidas

- **Use cabo de rede para filmes e séries.** O driver do adaptador Wi-Fi
  (Realtek 8188EU) do firmware original pode travar ou reiniciar o aparelho
  em reproduções longas. TV ao vivo por Wi-Fi tem funcionado bem.
- O aparelho só fala HTTP simples (sem HTTPS) com o provedor.
- Cada categoria mostra os 500 filmes ou as 300 séries mais recentes.
- Títulos aparecem sem acentos.
- A recepção por satélite foi removida dos menus.

## Arquivo `iptv.txt`

```
server=http://provedor.exemplo.com:8080
username=usuario
password=senha
ext=m3u8
```

## Como é feito

O firmware original não é substituído: é modificado. `tools/patch_fw.py`
aplica as alterações sobre uma cópia da memória flash do aparelho, e
`inbox/xt.c` é um pequeno programa em C que roda dentro do firmware e traduz
os pedidos da interface original para a API do provedor.

```
# tradutor (precisa de clang com alvo mipsel, pyelftools, capstone)
cd inbox && INBOX_DEFS=-DXT_RELEASE INBOX_OUT=xt_release ./build.sh xt 8824e918

# imagem
python3 tools/patch_fw.py dump.bin saida.bin --host <servidor de atualização> \
    --quiet --menu --keep-settings --autolive --trim-settings \
    --translator inbox/build/xt_release.bin --iptv-settings --version N.NN
python3 tools/lth.py usb saida.bin rom.bin
```

## Aviso

Use por sua conta e risco. Gravar firmware pode inutilizar o aparelho. O
projeto não tem relação com a Tocomsat nem com qualquer provedor de IPTV, e
você é responsável pelo conteúdo que acessa e pela conformidade do
equipamento com as regras do seu país.

---

## English

Alternative firmware for the Tocomsat Duplo Lite HD2 satellite receiver
(Sunplus SPHE1506, eCos). It patches the stock `LITE_HD2_1.80` firmware so
the box works as an IPTV client for your own Xtream Codes subscription: live
TV, films and series, provider settings typed on the box or imported from a
thumb drive, no intermediate server and no SIM card. No channels or accounts
are provided. Work in progress; no installable image has been published yet.
Use at your own risk.
