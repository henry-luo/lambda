// D9.5.6: native audio consumes owned WAV bytes; synthesis stays outside the player.
fn le16(v) array => [v%256,(v div 256)%256]
fn le32(v) array => [v%256,(v div 256)%256,(v div 65536)%256,(v div 16777216)%256]
// Soundflow's original mono PCM encoder, shared without changing its sample
// quantization; `right`, as long as `samples`, makes it stereo (`samples`
// the left channel, the two interleaved).
pub pn wav(samples,rate=24000,right=null) binary^ {
 let stereo=right != null
 let valid=if (not (samples is array) or not (rate is int) or rate<8000 or rate>96000 or len(samples)>100000000)
  raise error("audio.pcm: expected mono samples and an 8000..96000 Hz rate")
 let paired=if (stereo and (not (right is array) or len(right) != len(samples)))
  raise error("audio.pcm: expected a right channel as long as the left")
 let n=len(samples)
 let channels=if (stereo) 2 else 1
 let size=n*2*channels
 let head=[82,73,70,70,*le32(36+size),87,65,86,69,102,109,116,32,*le32(16),*le16(1),*le16(channels),
  *le32(rate),*le32(rate*2*channels),*le16(2*channels),*le16(16),100,97,116,97,*le32(size)]
 var bytes:int[]=fill(44+size,0)^
 var i=0
 while (i<44) { bytes[i]=head[i];i=i+1 }
 i=0
 while (i<n*channels) {
  let sample=if (not stereo) samples[i] else if (i%2 == 0) samples[i div 2] else right[i div 2]
  if (not (sample is number) or abs(sample)>1e30) { raise error("audio.pcm: nonfinite sample") }
  let v=int(max(-1.0,min(1.0,sample))*32000.0),u=if (v<0) v+65536 else v
  bytes[44+i*2]=(u%256)^
  bytes[45+i*2]=(u div 256)^
  i=i+1
 }
 return binary(bytes)
}
