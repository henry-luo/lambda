// D9.5.6: PCM ownership and exact Soundflow-compatible mono encoding; the
// stereo option interleaves a right channel after each left sample.
import pcm: lambda.audio.pcm
import synth: ~~.~~.demo.soundflow.synth
pn main() {
 let samples=[0.0,0.5,-0.5,1.0,-1.0]
 let bytes=pcm.wav(samples,8000)^
 var bad_rate=false
 var bad_sample=false
 var bad_pair=false
 pcm.wav(samples,0) ^ { bad_rate=^ is error }
 pcm.wav([1e31]) ^ { bad_sample=^ is error }
 pcm.wav([0.0,0.5],8000,[1.0]) ^ { bad_pair=^ is error }
 let stereo=pcm.wav([0.0,0.5],8000,[1.0,-1.0])^
 print([bytes==b'\x524946462E00000057415645666D74201000000001000100401F0000803E000002001000646174610A0000000000803E80C1007D0083',len(bytes)==54,
  synth.wav(samples)==pcm.wav(samples,24000)^,
  stereo==b'\x524946462C00000057415645666D74201000000001000200401F0000007D00000400100064617461080000000000007D803E0083',len(stereo)==52,
  bad_rate,bad_sample,bad_pair])
}
