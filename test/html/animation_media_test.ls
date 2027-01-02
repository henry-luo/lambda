import lottie: lambda.image.lottie

let animation = lottie.read("test/html/animation_lottie_fixture.json")^
let css = "body{margin:0;background:white} img{display:block;width:20px;height:20px} .lottie-player{margin-top:10px} .once{position:absolute;top:20px;left:30px}";
<html
    <head <style css>>
    <body
        <img src:"animation_two_frame.gif", alt:"Two-frame GIF">;
        lottie.player(animation)^;
        <div class:"once", lottie.player(animation,{id:"once",loop:false})^>>>
