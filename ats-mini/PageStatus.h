#ifndef PAGE_STATUS_H
#define PAGE_STATUS_H

#include <Arduino.h>

static const char pageStatusTitle[] PROGMEM = "ATS-Mini Status";

static const char pageStatus[] PROGMEM = R"HTML(<H1>{{title}}</H1>
{{{navigation}}}
<TABLE COLUMNS="2">
  <TR><TD CLASS="LABEL">IP Address</TD><TD><A HREF="http://{{ip}}">{{ip}}</A> ({{ssid}})</TD></TR>
  <TR><TD CLASS="LABEL">MAC Address</TD><TD>{{mac}}</TD></TR>
  <TR><TD CLASS="LABEL">Firmware</TD><TD>{{version}}</TD></TR>
  <TR><TD CLASS="LABEL">Date/Time</TD><TD>{{time}}</TD></TR>
  <TR><TD CLASS="LABEL">Band</TD><TD>{{band}}</TD></TR>
  <TR><TD CLASS="LABEL">Frequency</TD><TD>{{frequency}}{{mode}}</TD></TR>
  <TR><TD CLASS="LABEL">Signal Strength</TD><TD>{{rssi}}dBuV</TD></TR>
  <TR><TD CLASS="LABEL">Signal to Noise</TD><TD>{{snr}}dB</TD></TR>
  <TR><TD CLASS="LABEL">Battery Voltage</TD><TD>{{battery}}V</TD></TR>
</TABLE>
<P CLASS="CENTER"><A HREF="/screenshot.bmp">Download screenshot</A></P>
{{{recording}}}
)HTML";

#ifdef ATS_ADC1_MOD
static const char pageRecording[] PROGMEM = R"HTML(
<H1>Audio recording</H1>
{{{navigation}}}
<P CLASS="CENTER">Start reception in Digital audio on the radio before recording.</P>
<FORM CLASS="CENTER" ACTION="/recording" METHOD="POST">
  <LABEL>Seconds <INPUT NAME="seconds" TYPE="number" MIN="1" MAX="{{max_seconds}}" VALUE="{{max_seconds}}" REQUIRED STYLE="width: 4em"></LABEL>
  <BUTTON TYPE="submit">Record</BUTTON>
</FORM>
<P CLASS="CENTER">{{status}}</P>
{{{downloads}}}
)HTML";
#endif

#endif // PAGE_STATUS_H
