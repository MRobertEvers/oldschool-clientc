# Reference: Mod West designs an area in Jagex's map editor (stream transcript)

| | |
|---|---|
| Video | [Mod West Designs A New Area!](https://www.youtube.com/watch?v=hK7FwrU41C8) |
| Channel | Old School RuneScape (Jagex), on YouTube |
| Published | 2020-05-05 |
| Length | 3:09:08 |
| Retrieved | 2027-01-02, with yt-dlp |
| Text | YouTube's automatic English captions (`en-orig`) |

**Why it is here:** it is the reference for the map editor's grid-based editor
view. Mod West builds one map square live in Jagex's in-house editor and explains
the modes, shortcuts and tile properties as he uses them.

**How it was made:** the captions were joined into paragraphs of about 30 seconds.
Each starts with its time in the video, and the headings are the video's own
chapters. The words are not corrected. The speech and the video belong to Jagex.

**Where to look:**

| Time | Subject |
|---|---|
| 0:03:14 | The modes: F1 locations, height, underlay, F4 overlay and tile properties; F5 to F8 levels |
| 0:05:57 | What the tile property marks mean; link below |
| 0:09:13 | Brushes, and heights that start as random noise |
| 0:13:30 | Sculpting and smoothing heights |
| 0:24:10 | Lining up the edges of neighbouring squares |
| 0:33:29 | The wall shapes |
| 0:53:44 | Picking a loc from the map; rotating; 45-degree scenery |
| 1:02:49 | Blocked tiles; which properties exist |
| 1:10:10 | Visible below; copy and paste; find and replace |
| 1:16:57 | Overlay outlines |
| 1:34:31 | Building a bridge with link below |
| 1:38:14 | Overlay shapes and smoothing a river |
| 2:53:23 | Locs that skew with the slope |

**Words the captions get wrong:** "method er", "mapa de", "mapa day" and "the
method" are *map editor*; "link blue" and "link Blake's" are *link below*; "is
below", "it's blow" and "visible oh" are *visible below*; "train" is *terrain*;
"over they" is *overlay*; "author" and "orthographic afridi" are the
*orthographic* view; "Maud West" is *Mod West*.

---

## 0:00:00 — Introduction to stream

[0:00:06] hello everyone welcome to the live stream I'm Maud West apologies this isn't I'm not Margie I apologize for that I don't know the chat really wants me once there me to be there so what we working on today is a little design screen it's going to be slightly collaborative I'm gonna get some straw polls for into the chat and we're gonna get sir and you're gonna sort of guide where I'm going to get so we've got three straw polls of three questions so the first one is sort of setting the biome and the second second one structure and the

[0:00:38] final one is character so what I'm going to be doing is moving over to the main one for the second okay I'm in the meta so this is lumbridge I'm sure you've all seen lumbridge before I'm just going to you check the chat quickly while I do this there goes some mod handsome okay cool I like the chat the chats good okay so I'm gonna be essentially just making a small little environment let's get my file set up ready for that new file and we go got an empty map Square and I'm

[0:01:09] just going to ask mod Sween a question here just get him to put the first rule pull in cool so that would be the first

## 0:01:21 — Design choices via polls

[0:01:23] one's gonna be about the biomes so the three options are going to be the north so things are the thing Arctic actually listen here's what's actually says in in the store file so the first Arctic so he got Rebecca a wilderness intro heme is the first option second option is woodlands I think mr. Lyne Asghar Nia and candor in and then finally we got a tropical which is think cram joke Rhydian foreign desert photo peels off at that that's once you got that done over they move on to the second one for structure so between a hammer so a small collection of buildings a fort a medium-sized building

[0:01:55] and you know I might attach allowed I get to learn a second let me just so I'm solving control of everything which is a first for me say we'll see how this goes down a little bit I feel that making a difference not too much okay cool so then we have a for a medium-sized castle and then finally a helmet so sort of like a single large building for the environment and then the final question will be to do with also of characters one there so we're going to go with either holy neutral

[0:02:26] evil so we're looking at making site either a side up in this themed area a gothic themed one or as mr1 and hopefully this ties in quite nicely to the structures and the biomes I'm going to be doing some thinking of my feet but it should all be good so I'm going to be looking at the results okay so I'm looking at the results for the biome one it looks like Arctic is winning at the moment so we're looking more likely to make something like something Viking R'lyeh maybe add a bit of wilderness theme to it and maybe some drawing mountains into it

[0:02:57] woodlands is a close second and tropical is unfortunately losing I was expecting to make a tropical place I was hoping you know given the current situation it would be nice to make a nice sunny area but if we're gonna go to a nice cold desolate wasteland let's go if that fits with the theme of dead man cool so while

## 0:03:14 — Map editor tools overview

[0:03:16] these are coming in if I can just get more into the second one as well I'm going to just do a brief overview of the method er so I'm sure all of you know where we are here this is Lumbridge so I'm just gonna flick between the bottom floor and the top floor so you can see all the floors okay as you can see I also got an editor on the left here so if you've seen it a map is a map editor designs from before he might have a general idea of what all these things are doing but for those I mean it initiated I'm gonna go through it again so it's good to start with an area everyone knows hopefully wanted Lumbridge as we can see here on the

[0:03:47] other we have some recognizable shapes so we have this river going down the middle here you have the castle to the bottom left we have some green and yellow colors for the terrain and then some gray paths connecting it together that's all cool and the way we build these worlds if they have four different modes so the first mode actually visits a fifth mode we'll get to that one at the end f1 is locations so this is where I can put down all sorts of scenery NPC's objects walls buildings pretty much everything that you'd have interact with

[0:04:18] or would get in your way second of all we have the height mapping so here we decide the sort of the height of the terrain and how the player runs across it so we have a call mode here as well where we can sort of turn the editor into a sort of 3d view it's just to help us get the the height we want which is very handy go for a second and third mode we have underlay so if you think of the blended train so let's look at this river for a second we have this a brown train over here and we have this

[0:04:48] green and there's sort of general transition from brown to green and that has the underlay so as you can see we just paint down the block color and the engine does all the good work and blends the altie at the for us and then finally well almost finally we have overlay mode so this as you can see doubled something off here if I toggle that back on it shows us these big yellow blocks everywhere obviously it's quite hard to see what's going on that is just the signify that this is a free to play zone so I'm just going to talk about for now so you can see them a little better and I can talk about the other modes as well

[0:05:20] so in f4 mode the main thing that you generally throwing down our paths and waterways so they think rivers oceans you know and then also we have sort of tile properties so all these are red dashes here they are blocking or if they don't when you want someone running across the water they want Jesus and then we have these blue squares where it's all selectively removes roof if you haven't already got those turned off so if you enter a building you can actually see what you've gone they were a few other ones as well not use quite as much

[0:05:50] if you move up a floor so he use f5 to f8 sort of go to the different floors as you can see roofs the generally on

## 0:05:57 — World building mechanics

[0:05:58] the on the floor above as our upper floors of buildings as you see there's a lot more the icons here say for a second just so I can monitor that [Music] cool so the green circles are sort of like curves and we don't really use anymore this is a low detail mode so back in the day obviously if something had a worst computer though slightly led you to a mode in old make give them a version of the game is still slightly

[0:06:29] easier to run and in this case things that were were forced to visit below which is the green flash were assume removed so for instance these sort of crosses on the top of this wall let's get a good angle these are mapped on the floor above of this wall and in low detail mode they just went render as well just the sort of relief stressful in the engine so that's what those icons mean we're not gonna be using any of those as I said we don't have low and high detail mode anymore we've also got these Ealing new

[0:06:59] triangles these are a bit more complicated so the way they were player runs across the world as they sort of follow the terrain say if they wanted to go over a bridge you can't just put like a bridge model there because the player wouldn't have any way of interacting with it because they can only run across screen so how we do that is we have this mode called link blue and this takes the floor above and puts it the floor below allowing you to walk across the river so this is how we sort of built bridges so essentially just sort of link below everywhere you need to go and we're ready for the whole three and let's have

## 0:07:28 — Setting the theme

[0:07:29] a look at Paul to you first okay so we have the choices between a hamlet a four and a hermit so it looks like home it's lost with four twinning with 48% hamlin no second so we're making a medium-sized fort within a Arctic wilderness sort of zone that's quite interesting and it's quite quite fanatic as well yeah if we can get throughout the third Pole now while I carry on talking through the repeater that would be great thank you much Sween I'll say what we got here so

[0:08:00] that is that those are the four modes and just a brief introduction you probably get to know them a bit more as I start creating so we've sort of done with Lumbridge for now so we'll keep that in the background we don't need to get rid of it completely let's go to a new file this is exactly the area we have to play around with so yeah or seesaw number test they have a rough idea of how much space a single map file is but we have to work with so essentially for Lumbridge castles essentially so what I will probably plan

[0:08:31] to do is have a central zone with the structure in the middle given this an antique one I don't really want to put on an island so I might just have like a sort of surround the area with wilderness maybe you'd like some like these dead trees here yeah uses sort of a natural blocking yeah yeah let's go with that so let's start getting the base down so I'm just looking over at the would have thought an Arctic wilderness I'm again with evil that is perfect because those are all quite mattock that's nice

[0:09:02] I imagine they're doing a holy Arctic fort might be I mean there's definitely ways I could have done that but yeah zamorak is definitely the easiest option here that is handy so let's start with

## 0:09:13 — Terrain sculpting

[0:09:14] some floor so I'm just going to go to the Train I'm gonna throw down some I'll give it to the wilderness we'll deal with just the middle gray so we have down here a whole bunch of colors essentially that's all they really are they're just different colors of ground do we want these are when we blend it together anyway so it's not too important to stop some good place so we have a brush here it's a bit small at the moment so I'm going to use my plus/minus keys just maybe a big I'm gonna probably talk about the my

[0:09:45] shortcuts I'm using because I'm used to showing people around the method ER and the sometimes forget to tell them about much about the shortcuts thing so it's good to uh annotation myself that's okay cool so we're just trying to fill the entire area there with some ground and as you can see we can now see something in the game window over here as you can see it's all lumpy like it's hills and that's perfect because that's awful once that with the reasons like that is because every maps where starts are just sort of those sort of random noise it helps her it just helps certain areas like feel a

[0:10:17] bit less flat this is why sometimes you'd see um weird River weird like tidal waves in the distance if like oceans an ocean that square hasn't been flattened out in might this some bumpiness on it which is how we get there these are this funny memes with the I think there was a big tidal wave north of a tutorial island at some point I might fix that since then so yeah that's how that happens no it's also to do with them methods than singers a lot but I'll get to that so I'm just going to create a little flat plateau in the middle for my for my environment so you're just going to that

[0:10:50] I've got this strop I don't want to keep the chat open so I can actually answer some questions that'd be good idea with it what program I'm using this is our in-house tool the mapa de it's how we create game walls it's some it's very yeah it's very it's been purely forum for old-school and it's like some more questions Oh sleeper I'm sorry you're not finding this very interesting we've only just started it will get it'll get a lot

[0:11:21] better don't worry is you a setup zipping office yeah well I don't have Peter so the question was is my setup different to the one in the office so it's the same computer I have the same amount of screens and I'm Santa chair say yeah this is pretty similar the I suppose I don't have people around me and you know I can't really speak to people so it's slightly yeah is it isn't isn't the smoothest of transitions if you don't have to be able to talk to people at a moment's notice so what I'm gonna do

[0:11:51] here is I'm going to do a slight smoothing of the entire area now am I making any Rock cramps one I mean that's not all that's relic is used for it's got other I mean the probably will be some rock crabs if I put like a nation down and I want that area I can put some down but it depends what we really want this for this is just a little bit fun we got here for three hours so here from three to six probably should have done that in the entry live online and yeah we're just a probably take a few a breaks every now and then I'll probably

[0:12:22] do a break at four just to see where out and we went I won't go away anywhere but you know just as of analyze what we've got done so far and if we want to change anything so let's look like a lost castle yeah so I was thinking so like um so think of the ruins in the wilderness I don't need to make it quite Azzam that's destroyed but maybe sort of middle ground between bill and maybe seen a little bit of war I don't have to be too wildernesses oh I want to do a sort of a mixture of those three areas I sort of mentioned in the initial questions so sort of like a

[0:12:54] fusion of relic wouldna sand the sort of arctic region we've only got maps way to do it so it might look a bit bisley if that if there's too many say we want to have like a single peak somewhere over there and it will fall down here so in fact yeah I felt like a given this rock home you do want to mountain so I've got my little flat area here but I'm gonna go into I tried to save it but that's not my work is it fact no I've only and I'll save it because it's always good to save your work so I'm just going to say that

## 0:13:30 — Mountain creation

[0:13:30] handy cool so much between someone it collects and great answers from you guys great questions for you guys and now I do some answers Co just keep us coming in what's this for so this is just little bit fun this isn't it doesn't necessarily going to game however this is a munich ongoing game in the future obviously we set this out we didn't really know exactly what this would look like we had a rough idea but we so if it if it turns out that this could be used in the future

[0:14:00] definitely it could be going in I'm thinking given I'm giving myself one map square to play around with this could then be extrapolate onto two maps but as like moved over they're given a bit more space on the outside and it could be turned into a slow form of competitive map via for last-man-standing or other things but there is no promises there's nothing planned it could be used since that's all I'm trying to say let's go into the height mapping mode yeah and there's build ourselves a little mountain let's just get the terrain down first they sleep on trying to see so we have some tools down here where they get increase and decrease and choose the

[0:14:35] increased one I'm gonna start building up so I'm just going to start sculpting like that as you can see sculpt over there didn't really work - oh and that's because I didn't free smooth though so I'm just gonna give her this again and just smooth these out when it's um so basically green means that it's set to a value of zero and it just runs off this sort of so this is random random noise generator I think you just Perlin noise and all I'm doing here is I'm blending it so it's saying it there - the exact number that it well they're setting it roughly to the same number it was before

[0:15:05] so say like this was at value 30 it's going to smooth out to be around roughly 28 or 30 something like that but it just means that when I um start smoothing out layer it doesn't look a bit strange we got ourselves a little hill you want to make that a little bit it'll be nicer let's just move that again and we still on the increase so it's just slowly paint this up here somebody mentioned a bounty hunter critter mmm

[0:15:35] not making about any on a grater although that would that would work given them given themes I'm getting with her I sort of this is more about just sort of getting everyone in on the approach we take to sort of assembling the levels and a nice quick little design stream sort of extending that so what I'm doing here is what while we can increase we can also hold shift just move out as well just to give a slightly better transition so what we do is on top of this hill just so we get a nice sense of scale I'm gonna give us a

[0:16:07] little mascot I'm gonna use oh wait movies good let's just go with Bob maybe game it's getting Bob on the oh okay this a fair little hill but must be a bit more mountainous say I want to put so I'm gonna put this fort in the middle this have some natural barriers and say there's a reason why they built up here

[0:16:38] I don't want to build on a hill to build too many things on hills lately so let's just build up around here do you have to be an artist to be a level designer no not necessarily they're actually fairly there's overlap for us in the optical team most of the level designing is done by the artists as we are the you know we use the method of the most we generally

[0:17:09] make up the assets assemble them out well that being said doesn't stop any developers from making their own map squares and I encourage it because it is nice to see what everyone else can come up with but it is definitely something that I enjoy doing it depends on the company essentially some people would have sometimes will have dedicated level designers someone have funny mixes and we are quite mixed as we are a fairly small our team there's three of us and an art

[0:17:40] director what me meet mod West mangy and Madre and then our director Monteagle but we are indeed expanding so that's sort of my natural barrier here so let's just get like a I'm gonna answer another question quickly I'm just going to put down some slowly get down the the size

## 0:17:59 — Fort layout planning

[0:18:01] of the four bursts before I start before I go any further so I'd like to use the 3x3 tool because it gives you a good idea of how large or how large the area is your painting is because you can just imagine your character in middle with tiles around it so I want to grab a nice color for the world I just closed that let's bring that back up that was my which was there's my search I've actually never done it before accidentally close down on a little

[0:18:31] window bring that back again and ask it's just like with black because we can always replace this at the end so currently I've got enough room for say a 12 by 12 building there I'm gonna get out of top down into top that made even and throw down like that let's say that is roughly where I want the fort to be well they're saying that

[0:19:02] they could be a little bit bigger I suppose we won't do we have we want the entrance to be asked the question we don't want to be that side do we hey let's orientate myself first okay so we got the mountain to the east of the West should rename my sides and again we want to put the door facing this way out and get this answer question I'm gonna read the question my head first okay yes so this is an in-house tool unfortunately is in available to the

[0:19:33] public it relies on having access to all of our backend sources to get all the resources for it so it's not really a thing that we can just open players unfortunately however I am there is something I'd love to get push for in the future because I imagine if we had help with from the players we could get some interesting community designs slightly pushed out while looking at that that it doesn't necessarily need to be square I can make it rectangle if any to like even changed the shape I don't really want it to just be a single for I

[0:20:04] wanted to like a like the main fortification but with some buildings and maybe a small wall around the outside so potentially it's just you get the general shape of it down like that and then like another building out here and then it's doing another building there we have potentially like some we're actually getting quite close to right here yeah well we walk out that lets us to another question say how large are the map files normally so all the map files are the same size they are size the size here I think it's 64 tiles

[0:20:37] by 64 to give you a rough idea of how how large they are we don't always have to use up the entire area of course and you can stitch different map squares together to anyone's so just an idea of what is inside a single map file you can sort of see this rough hopefully you can sort of see this rough grid so for instance trailer village they are quite cleverly fit the entire town home city town into a single map square it's a lot of a lot of this reason why things are square is because

[0:21:08] the map father square same with Drano mana that sort of nicely fitting into one map square same the grand exchange see that's all generally how big are I'm at Falls are I just saw what's this dough go through picture this is just a

## 0:21:22 — Personal interruption

[0:21:24] little design scream we're gonna spend three hours just building an environment early stages so far working a bit slowly Oh a friend a minute oh there she is oh sorry my cat wants to go out give me one second let's just introduced her to the stream because you can't do that at home she doesn't really like being picked up so I'm gonna put that down now Johnny go outside it's not like we're out a second

[0:21:54] [Music] go on get ye you do you see she doesn't like that side Sara that cats been difficult not just get restrict there we go kitty you got you're famous now Tallulah what's the name I just yeah I just told you it's Tallulah she's a British play and she's looking at me with um disgruntlement this is probably the one

[0:22:26] inconvenience of working from home is the cat is very confused cool let's go into another question while I start building out this area here so actually

## 0:22:37 — Environmental details

[0:22:38] before I go in further let's figure out where I can put good floor let's figure where I can put some some water we need some bodies of water because any tea you know drink right it's first of all to pick up Bob and put him just put a few these down here just we have a reference for scale because as you see these people are quite small and you can when you've got a quite empty map by this you can get a bit distracted how much space you have as you can see I've already gone quite close to the edge of the map file so down there and get another

[0:23:09] question how did we create maps of for the tools created I think this tool was created so we could make maps there was a moment while old school couldn't have a didn't have a method maker and I know ash did some was a tree to create a few things how we did the nitty-gritty details are probably a better question for him but yeah it's it's quite difficult you can't really create new environments you'd have to reuse old environments in clever ways say yeah it's yeah without

[0:23:39] the tool struggle how long is the training period with the method so the method already works that the question was how long is the training period so generally sort of show people through the map editor takes roughly one to two hours obviously that doesn't make you know everything I don't really think I know everything it just takes a lot of them stop playing around with it and practicing testing up some things just make sure the cat still there so yeah I mean yeah so the trainer takes about two

[0:24:10] hours actually there's more training involved the separate from mapa de obviously tying it in with code and other things making the actual location file themselves as well is another lesson yeah how long it takes exactly I can't really put an 8 but a number on it because it just helps to sort of get into the math better itself and just I'll play around and experiment and just sort of figure out how everything looks nice together and just play around fun really next question you sure if you know Jason Maps square with the edges line up automatically or

[0:24:41] what you have to blend them together so if well unlike this one because I've called this one a name it doesn't really know where to put it with inside the map but as all as you can see here lumbridge is named 5050 so it's sort of something like a grid if you put one called 5050 one it's gonna put one next to it and it will once you open it close it again and it knows both those exist it will give you this sort of or as you can see here the edge of the lumbridge map ends with this gobbling but we can see another 10

[0:25:12] or so tiles out maybe it's 12 so you have a bit of um space just to see how it blends with the next map square and that's about yeah that's what you really need to see I see that's my question awfully yeah if this if this hi mapping was appearing this hi toppings down here you could use the blend tool to blend it certain so I think it's like bomb left so I think this male square has control over the bottom left so if I wanted to sort of blend this court this a bit better I'd have to go into the map square north of here and blend it like that are you

[0:25:47] doing any couple embossing lumbridge nope this is this is just Lumbridge I'm showing you leverage as a as an example this is this is what I'm working on there are a lot of rooms come he gets lit more lived-in than the normal coordinate star areas oh yeah for sure I don't this won't necessarily look like an area from the wilderness it's gonna be solar and a an amalgamation of sort of Viking and the wilderness and some troll areas as well so let's get back into it and I want like a rough wall if I don't know look at this building here it's too far out

[0:26:17] so my if I don't use that as part of the fortification actually yeah that could work so you can actually build the walls between them so I'm going to do is grab

## 0:26:27 — Constructing fort walls

[0:26:27] a wild wall this is just a it isn't this isn't necessarily going to be what the final I said sir although this is a four and it would fit quite nicely and I'm just gonna put down some more tea so I was thinking having some yeah seven a basic fortification around the four sort of links into the surrounding hills so it's got like a natural barrier and then a an unnatural one and let's also have some water I got mentioned earlier I think we should probably mean here let's make

[0:26:57] like a river I'm just gonna stick with some basic water now we can always change this to something else at the end if needed always makes sense to have a Silla asset like a settlement next to a body of water could you got somewhere to drink from so it's maybe putting this here turned up a little bit as you can see it's very smooth the moment and I will get to that section later as you can see we have a bunch of other shapes here where you can very painstakingly go

[0:27:29] in and smooth out these there's a corners I'd like to say it one leaving quite rough for now just to get a rough block out accidentally choose the wrong one there let's bring this over a bit so I don't have to go into them the next map square sort of make the transition so cool I will probably build like a little bridge here to build up around here as well and we're going to get through another question while I go through if I don't

[0:28:00] just look at this stay hydrated yep great advice there in the chat they hydrated everyone got myself a nice bowl of water here I probably should have refreshed it before the stream but I can't get another one if any team sweets okay let's be honest to finish this height mapping so do you want this to be

## 0:28:22 — Finalizing elevation

[0:28:24] a little bit taller it helps to be an orthographic afridi here I don't think you can actually see these dropdowns but when I got up here there's lung obviously drop downs from these files here which is what I'm using to change the view there's no shortcut for that cool I'm just gonna build this up here we sort of want yeah this is the matchup with the wall or whatever you want anyone to be able to pass over this there so we're gonna fill this with rocks I might have like a path around it so you probably get like a vantage point from the inside but the outside I want it to be quite and unapproachable

[0:28:58] the way this could be used in the future I could build out so if you mention I think that's the first I can scroll out okay yeah so you imagine this half again over here and this off again over there so this would be like the central area of the map and this could it could work quite nicely as um as if you know a future pvp map there is at least I know I do and maybe a few other people in the team and maybe a lot players really want

[0:29:29] to push for maybe some new and interesting last-man-standing maps so this could tie into that and that would be quite nice I am a big fan of the current so good on increase of the current LMS map its could do it's in Polish let's see what yeah it's got some pokes there something what I'm making see it was pretty much what I said I'm just sort of having a little fun fun session in the method where we've had a bit of guidance from you guys and once I got a bit more down we'll review this at four o'clock and

[0:30:00] I'm gonna start taking suggestions from the chat what if he was something to play on your guitar there Oh mmm I don't know I've not played that in a few weeks I should really be thinking more when we first started lockdown I was playing it more I know that she's getting quite good again I mean yeah I'm not I'm not great you know I'm not playing that yeah uh recently what did I play I did know when we get into that skate to another

[0:30:30] question so what did you do what did you study to become a level designer so I started my my journey to being a game designer by going to college I just went to the college right next to the psychics actually and and I did I did a was called games development in production it was a strange course it was it was very good very helpful it's not definite a lot better now that was eight years ago

[0:31:01] when I went see a lot cell phone tech changes since then and waste through the things that have made the whole process a lot easier and then from there I think it did more to use at college you know I don't like these hills yeah let's keep doing the hills I'm getting started to use a college than four years at university doing a game design a programming course and then then I applied here that's my journey you would expect someone to do a games design a programming course this sort of game or into design and programming then ah but

[0:31:34] I always had a fondness for art throughout my entire life and it was something I was doing in the background and as always the thing that seemed a little easier to do than the rest so I never really focused on my art and I was always making like my own art for the little games I made and so I eventually just sort of developed this low-poly style and then as University was coming to an end as like oh oh school this could fit quite nicely I could be an artist a bit bit of a why Eva oh not too much more money still relevant right it's not tall enough so

[0:32:06] I've kind of want the foot to pop up a little bit but uh above this so just again idea of how tall the fort's going to be let's go height mode and just give it a rough block out oh that didn't work oh it was wrong bad that's why this is

## 0:32:25 — Structure assembly

[0:32:26] really cool thank you I mean the other can't really take too much credit um just making maps for school is really cool it's just a cool thing to do sort of one feel but so as you can see here Bob's got a bit of room to walk across there but not not a crazy amount so I want widen out a little bit and maybe make some of this taller if I don't might turn it into more of a mountain as well okay let's get wide let's just do what I just said and now we gonna figure out whether to map the walls on the inside or the outside this is a question I ask myself every day which one is better outside or inside a

[0:32:59] delay we're gonna go with inside because that gives me slightly more room li so what I mean by this is this walk here is double sided as you can see it looks the same on both sides so I could map them on the outside of the map Square or on the mascot on the outside of the title or on the inside of the title obviously is miniscule difference with this particular Walker but it's always good to get that figured out beforehand so you don't ya try to yourself and they're saying that this walk it as I said can be used in both ways but I wanted to

[0:33:29] swap out for a one-sided walk in the future that had like castes or brick on one side and say wall pay for any other obviously if it slip around the wrong way it's gonna have the wallpaper facing outwards which might look a bit strange but with the wilderness walk in you're not gonna come to that problem too much I'm just gonna throw in some so yeah I walk it's a made out of five pieces as you can see here we got tight one two three four five three yeah one is a straight two is a filler three is a

[0:34:00] corner for as a post and five of the diagonal and then you're used to create you know smooth flowing walls I say that smooth as they can be if you only really limit to streets and diagonals something I've noticed a lot in some recent fake maps made by the players which are fantastic I would highly suggest these keep on coming because they're great to look at no it's the there's been a use of like curved walls quite there and I would love to be able to do curved wall sliding my really safety buildings would be really nice but unfortunately whenever we try to do a circular building it has to sort of be

[0:34:31] more hexagonal then hexagonal and just purely straight really round see actually what I mean by that I don't mean to do the entire the entire bottom floor but you've got carried away so let's just finish that off I know there's no windows at the moment soon it's gonna be quite dark building but that's a problem so that looks like a nice area cheese there we have some corners here I might use these for some spiral staircases because there will be a nice way of saving some space and then

[0:35:01] we have some nice central area and I can always push in purple things around if I need some more space later down the road and look for another question how far below sea level can you go you can't so generally sea level is set to if I just save this file hop back over the

## 0:35:19 — Dungeon mapping explained

[0:35:19] lumbridge it's generally the sea is set to the lowest value which is one and generally we just have to you know work around that generally most like sort of lowland areas are between 0 and 30 maybe 50 Valley the valley was all up to 255 there's only a few places actually use the highest value so if you look at top of my white walkabout in that uses a I think parts of backstory and falls and maybe some winter Todd and some other

[0:35:50] places there then you know this from this high map video though I think super made recently see that was quite quite interesting I never really thought to look myself so you can't really go below sea level awfully we do have underwater areas and those at all just faked underwater areas they're just normal map squares with sort of water ever lays so you're not actually going into like you know actually going underneath war deliver instance how come you can see the tower of life from the Corp cave with Finland's where memories will be

[0:36:20] placed so we have this map here that you all seen it's the world map was over a separate map which is the dungeon map so the question was why can they see the court I didn't that I can never tell if I'm reading the question now if I'm saying in my head so yeah why can we see the tower flight from the Corp cave if I go to dungeons you'll see just a bunch of dungeons all maps next to each other I think the plan from this was initially to map them to a relevant place

[0:36:51] so with fala doors dwarf in mind these connects and match up quite nicely with the overworld same with the whole entirety of Eric's sewer oh well you can't see this menu I just looked over the stream and I just thought of annotating puzzle Umbridge that's I don't know many times I should try to show you them after that this is actually really unfortunate because Julie this is a really cool dungeon map that you never gonna be able to see now yeah people are laughing at me it's good sweet okay yep essentially what I'm

[0:37:23] looking at I'll just describe it with words essentially have all the on the underground maps in fact mmm maybe I'll show a picture in the future I figure how I can do that I forgot the floating flowing maps they're floating windows in the mapa de I'm being streamed I did but everything is quite messy I've wanted to sort of make um a very pretty version of the underground map but it just it doesn't really work because not everywhere lines up perfectly and you think about the underground you can't really just assume it's one plane you'll

[0:37:53] see this or like quite vertical and just because these are there's a dungeon here and it's dungeon here in the same place one could be lower than the other one so soft the way I see it and it's quite hard because of that to make a fully fledged dungeon map but the reason you can see the tower of life from the Corp cave it's probably because they mapped near each other and they are not made from the dungeon map they mapped on the potentially on the extra map and things are a little less sense a call when you get to the extra map obviously with the default render distance from a problem

[0:38:23] to see these other instances from where you're stood the cop cave but when you have a slightly larger end of distance you might be able to see a little more sleep like that cool take a picture put on Twitter I don't want to say okay cool yeah I'll make sure that we like I'll show you off show off the dungeon map at some point in the future that's something to look for T that's for sure okay cool next question

## 0:38:47 — Building interior details

[0:38:54] alright Scott Conant's the last question can you please show explain how ladders caves etc the leads of different map squares work well the way well just obviously I'm not a programmer so I can't go into the exact details but I do know the basics I think of it with a ladder when you click on it it's really just teleporting you to another location and it just seems like you're giving inside a cave and that's pretty much how that works so if we should be on another map square somewhere else and you're so being you just be a character being moved over there you know actually

[0:39:25] entering the cave or climbing ladder obviously the ladder to solve you teleported up one floor if it's a ladder if it's a staircase you might be moved upward up and over to be at the other end of the stairs which is downstairs work yeah it's pretty much other how that works here's the map file and trunk the same thing no not quite yeah you can I don't know what the exact that what finds a chunk but I think is slightly smaller than a map square which is why you'd suddenly run into loading barriers like in the middle of maps were

[0:39:55] sometimes cool that's sort of questions for now I'm going to get back to you just doing some modeling modeling in that building so I'm just going to get some height to this to this tower so I think the first and second floor what ground and first floor should match quite nicely so just going to out some walls here quickly it's easiest to get the streets the street was put down first and then getting off the words and paying some corners I could put some diagonals in to make slightly more rounded building but I

[0:40:27] think I want they're quite a blocky building for now but that could change

## 0:40:33 — Adding staircases and roofs

[0:40:33] who knows cool and so we've got a second floor there look over here for some chance just what my wife nan say yep just do another update for people who have just joined so I'm just sort of spending the next so string three to six we're doing just some sort of collaborative design and building out environment and we're giving to initially be decided on the biome structure and sort of characters

[0:41:05] the viceroy pole I'm going to be just working on filling out the area with some stuff relevant to those themes as well as taking some you know feedback from the Chancellor going and then we can fully touch base in about 20 minutes or four just to see where we are at it figure what we need to do and yeah again a5 and yeah pretty much what's gonna be doing today well this released I've already asked like what answered that question I don't know it would be cool definitely it would be cool to to have players contribute and see what they can make as someone who's um kind of obsessed

[0:41:37] with Animal Crossing enjoyment I know what it's like to house off she designed things and games and yeah that would be really cool for sure cool let's make another floor this building so I want ya I want these first two floors to me the same and then in the middle it's gonna have a on the third next time it's gonna have like a tower from that over the middle so I'm gonna throw down a floor so I'm gonna go down to the bottom floor again grab that back floor and put it on here so we have something to stand upon it makes us building a living more solid

[0:42:10] and I'm gonna put some more flaws in note for my walls in this one we've want a little bit of a walkway around this but we don't want the tower to be too did white wasn't sufficient plenty of room and then for the final floor on the top let's lock up as well and now I'm

[0:42:41] sure there will be a type of wall with a Battlement right there wild one wall Battlement so now I can put that over the top to top off the building obviously I will punish it a bit more later but for now we just want to get a rough block out of what this areas on I look like so we have a nice fort here it's not too big you have our natural barriers around here with the mountains and Bob's keeping a good eye on everything and all of his bob brothers hopping out as well I know those two have been separated

[0:43:11] machine ok don't box law let's put these buildings in serve this as a I won't want to be a blacksmith and then want to just be those just the barracks good work it quite nicely although you might want to bring that in a little bit more if that's the case it's a bit far out the moment it's bringing in like see

[0:43:44] hmm no further have these walls one one wide or just - yeah it might seem a bit that it was just one so what am i doing bill these walls out to have like the space between them as well so yeah something like this oh that's the wrong type of wall that's why these um if they have selected growth flashes set flashes red if I pick up different it's just to make sure I know what I've got and focus essentially so there I didn't really pay too much attention and put down the wrong things but it's easy to fix

[0:44:14] so yeah I'm like yeah I think a thick wall like that might be sick well I said it might be out a little bit nicer aesthetically I might yeah may feel a bit wall solidness I will give her the check she bobs yeah they're all the bobs I'm showing all the bobs [Music] okay please make it there I feel old school I will make the verify old school

[0:44:45] however is worth noting that old school is a fairly subjective if you have something but I'm not making any immune assets I'm just so using assets from around the game so she'll be good without so let's get this one down let's get the entrance to an entrance facing south yeah that works me and this one we're gonna get this one facing I know that wasn't facing South was it I as someone called mod West do

[0:45:16] you think I'd note the directions of the compass but I don't clearly this one's facing south that one was facing west okay there we go cool let's cut that down it's put

## 0:45:27 — Refining structure layout

[0:45:28] corners on that build in some odd waste yeah exactly waste site is the beasts side another switch means ya see now I've got a question to ask I've mapped these on the inside but now I've got this one towel thick wall and now I need to question whether I'm putting these on the outside or the inside I'm gonna go on the outside which is different and it might complete eight things later but we will

[0:45:59] deal with it they will work for now and that one you see on the outside if I'd outside what's best yeah outside what's best and you can't really tell that there's like a gap here but I can some want to put some corners on there as well just actually kid tell it definite looks a lot nicer just like that so we've got a sort of mini a miniature entrance there you can even put some flooring there so they masala defied

[0:46:32] apologize if you can hear my family members they have very loud voices and like it here they'll say they're just right that you can hear them what Weis like that was good pun just gonna look at though yoga which took me as well yeah you got it in the background I can't nice [Music]

[0:47:02] ok let's pitch for another question there are limits are the limits of the high limits mapa de or are you free to create a structure as large as you want so there are limits much like with everything there should always be a limit but we can get we can get quite quite full I did another truly tried this I said so just to clarify there is a slight limitation not so much to what we can force tangent 3 but what sort of

[0:47:32] will render so if you have a really really long polygon and at the bottom of it is below the camera and the top of it is above the camera the render is gonna get quite confused because you don't have like your standard Zed buffer is trying to do this off clever sorting method that I can explain and sometimes let us get confused and those are the limitations I don't if you never noticed this but when you're on the Redwoods or if you stand at the base of the redwoods you can sort of get this you can sort of notice it on them where the sort of polygons start to tear and that

[0:48:03] is that was pushing it that was pretty much the tallest structure I could create so yeah the redwoods are a good example of what how tall things can't be however with our current graphics saying this probably be it doesn't look gray because you get the top of a top of a bit of the redwoods and the render distance isn't quite far in fact I think in the default and you start stuck you're just at the edge of stopping rendering the bottom floor which can look a bit strange so yeah there are limits but it's good to not get too close to limits as it can cause their name aesthetic dispersion

[0:48:36] you're doing cool could you show or explain how the method it looks when looking underground see it is pretty much the same I can while I can't show you the dungeon that I can't load it underneath so I will do that so let's go to you dungeon let's get one everyone knows so let's go to these sewers this is Varrick sewers let's get to this is

[0:49:11] Oxford this is more Moss Giants and then edgeville and you live press the sewers down there so yeah this is like the area with the red spiders it's the way the way it looks more like cave is just to do with the assets so the way of sleeved with walls with a building I just do a sink a wall here but this has got sort of like um more built up asset as well as it's got the floor above as well that's sort of like pushed down here to sort of give this sort of plateau look over there see it is it's slightly different way of building an environment perhaps next time we do one of these

[0:49:41] live streams I can show you how I'd go about building a dungeon as well so yeah that's yeah pretty much what a dungeon looks like as you can see here there's lots more space around them because you don't need to tunnels to connect cool let's look at the chat we've got any other questions roofs wouldn't be possible to fix roof still it better engage with roofs off yeah it depends on how the artist or

[0:50:13] designer built the environment there is some people decide to work some of our older environments have some of the sort

## 0:50:20 — Interior decoration

[0:50:21] of like yeah the upper parts of the cave sort of remove the roofs it purely depends on which part is I have noticed a few myself because I like to try and play with roofs turned on just to see what that's like I know a lot of people don't because you can't really click through buildings and it's just a little a little bit more tedious yeah definitely there can be some a little more polish in some of the underground areas but going through the more will take time [Music]

[0:50:52] okay say someone's asked for those unfamiliar what is my role so my role is descriptive it's artists which doesn't really say much it's like from I create art the yeah I need to quite acquire if you paid money so yeah we have it depends say artists you know make the art create the levels for the developers who obviously program all to make make all the things work but yeah there's meant many of us do they're different

[0:51:23] different levels of level design and game creation stuff like that yeah I'm glad you're enjoying it I was the enjoyment stream do you happen to know which community I'm sorry I can't hook you that yeah just message one of the CM team I suppose sui nor acorn with grinder redesign what's happen with the coronary design that's still happening in the background the out kind of think to update you about today but hopefully in the future

[0:51:54] I can do some like that if I was in the street where I'm doing some of the work I've got to show you but I didn't want to close the matter at this point because they might mess with things say next time I'll make sure I'm in the correct stream so I can show you some show you some cool things that I've been working on my spare time to do with the coronary work but yeah nothing to update you on at the moment for that I could especially add some things to this level because nothing's changed in a while and it's probably got a little dull and we don't want that do we say let's grab my pirate fit let's figure out which one

[0:52:25] of these buildings need to be tallest so we want this one to be what was it something the tourists and the blacksmith doesn't need another doesn't even other floor so that could stop there and so on so yeah if I may it's on a barracks that means this one will have only balls so let's give it some more if item I even put a door here so he can walk out on the CD balcony that in fact let's pretend I had that plan from the beginning like ever doorway there easy

[0:53:00] access to all should I put that one up a floral oh I've kind of wanted to do a different type of roof on that one so I might put some stairs there to get up to there so that's not tipple in I'll have to make sure that all fits together nicely might resolve the assets I might put up there will you know face that when we get there for now let's just you know the rest of these parapet zone or battlements for now wanting to do

[0:53:30] balance on here as well [Music] just to remind myself that this oh just make it so it fits nicely say cool

## 0:53:44 — Adding functional props

[0:53:44] I suppose this wall really should match the other ones but at mine yeah I'll come to that wall here and let's get this building finish grab so I'm doing here to grab the the the location is using the graph key or the grave key it's just the one right play the Escape key I'm just using it to like select things essentially if I try and select nothing it defaults to the top of the list which is the hundred Dave salable which I'm sure many of you have seen it's in evil Dave's lair and sometimes mapped accidentally because as I just

[0:54:15] said when you accidentally press the wrong thing you have that selected and the other day you may have seen a bug where one of these are just sitting around anyway what's that doing there oh that's why leave that in there so they can get out onto the Bauman's and I might do the other side as well that would make sense and just to remind myself that this is gonna be barracks

[0:54:46] I'm just gonna find some quick models they don't necessarily need to be easy final ones but just to give an idea do we have any bunk beds we did perfect so I was gonna throw in some bunk beds in here just feel a bit you know cuz you know you don't wanna give them too nice a bed and you want to fit as many and many warriors as possible so that's given bunks put a few in here there we go that feels

[0:55:17] probably a bit too busy but we came up that later it's just the birth so I know what that rooms for and now let's go down here let's grab ourselves a table hundred Dave big wooden table I do like they were speaking they will say let's throw that down through some across the in fact you know as you as you usually

[0:55:47] for this I would um I've create unique assets for the location but given the widget sort of doing a little design Streep here I don't wanna be too precious about the assets under only when we jumping from different programs and usually I'd have to go into the UM sorry in the script data and set all these up but we have so many convicts that and this isn't giving any live anytime soon so it's not a problem so yeah I've got some tables they're actually proper figure I want to put the ladder first this corner seems quite empty so let's keep this corner up

[0:56:18] to down here that's cool that it can be right pushed up down there we have do we need some light well maybe don't need these actually we might just go with it one central table when we replaced that with a better asset when it comes through it core doesn't want it too close to the wall too close to the door you want a bit of space in fact over here there's way more space and let's just get a quick chair as well doesn't matter which one or they don't want that cutscene one [Music] the rocking chair at Mike's oh just a

[0:56:51] basic chair that would be so what we can do with scenery so sceneries are the type eights down here we've also got type 9 and it just rotates it 45 degrees so you can add a bit of variation to your scene don't want to completely remove the table so it makes the chairs look like they're in use give it a it's good to mix it up a little bit I'm just gonna grab a ladder so one thing to take note here is that all these assets are going to be quite you're gonna be quite a they're not gonna really match too well but that's not a problem I will try

[0:57:25] and fit the nicest assets I can but it is just depending on the time and speed and I can also replace these afterwards it's not too difficult we have a search and replace one there we go Nevada might

## 0:57:36 — Linking map floors

[0:57:36] be a bit too tall that's perfect and it's going in this direction so let's up against the wall like say and then this has a top and II go above it and map the top down to line up so that is someone else tell you how ladders work that's how we mapped them down as you can see it was one location here and one location here we call the things we mapped down locations scenery I supposed to prepare word for it so yeah I mapped down this ladder

[0:58:07] scenery here this could be clicked on obviously we'll just to put a player up one by one one floor and put them here say we got ourselves away up to the top and yeah we don't need a ladder for the for the young for him although I suppose we do I'd have to get up here and I dunno there's a nice set of stairs somewhere so another way to you its orthostats if you don't want to just know every single name of assets in this browser here another way of doing it is

[0:58:37] to just go to that map square so I pretty sure there's a nice ladder in lunar Isle so I'm going to load the lunar our map square you can't see me this apologies and we'll have a look at there staircases don't pressure their outside or not their inside there they are

## 0:58:56 — Creating custom assets

[0:58:56] yeah it's quite nice where is that say effect just pilot over that and then I just pick it as you can see now they're flashing they're highlighted I'm gonna close that map smokes I don't need any more and then I'm just gonna take that asset and put it there as you can see doesn't really work does it and that's cuz I'm on the wrong floor there we go now works and then you remove that perfect we have a way up there so that will be got on to that fortification and of the go in here

[0:59:29] there obviously that's not the best way so we probably do want an external way to get off the top there as well so I'm gonna go back to the bottle floor grab that status again and then figure out the best place for it I could make this building a litte bit more interesting interesting yeah it will sacrifice a few of the beds but would any of those beds in there I think you look quite nice pushed into the corner there but we need

[1:00:00] a way to get up there so it's just lightly moves these things around so that does sort of block that if let's just have three bunks oh yeah that's still a good six men that should be enough we're maybe a few more bunks in here as well - I mean doesn't have to make make perfect sense does it this isn't a realistic proportioned environment I mean environment itself is but you know the whole world isn't safe

[1:00:31] actually find that's quite good room if put some crates in there and some armor stands and we want to make sure that this room over here fits the furnace so let's grab the furnace so that's the furnace from a high so that's the way quest you're saying all the interesting naming conventions that the artists and the developers have given there their object is that their sceneries so it was quite interesting I have noticed there's a question about kutsuna sets this answer that you just mentioned

[1:01:01] cutscene assets why are there separate it's for cutscenes and the game world how are they different so with I think the cutscene I said you're probably thinking of Oh should I press that button then I trying to open the open the script editor now thinking about it okay we'll leave it to its entices and I want to do that let's look at the scene yesterday you're probably talking about Oh am I been the Dave stuff although if I type in chair again yeah it should show us the Copeland

[1:01:33] chair from 100 so the reason why this chair so the reason why the scenery chairs for these guys say obviously this no there's the scripted huh right on time I just open that I

## 1:01:45 — Setting path blocking

[1:01:47] shouldn't open above me so this chair has been rotated on its edge this is the chair the what will face and pen no sir argue another so the reason why this has been saved out separately is because this one needs to have animations attached to it and it needs to line up specifically with those two goblins as they fight over the chair I assume it's been awhile since I seen that cutscene in fact they are actually they're frozen so they're not animating but the the chest only push on to its side and as you can see here in the map better itself we don't have the ability to control the actual asset itself aside

[1:02:18] from it's like orientation of which way it's rotated and on which floor is we can't like control the that sort of retention quite actively inside the map editor but it's still even if we could it will still need to be you know made specifically for certain cutscenes if there's some certain things that need to interact with it and it's just generally good practice to not map things that have potentially code attached to them anywhere so which is why I probably could go through this at the end and just sort of make sure there's nothing floating around that ties in with other

[1:02:49] things because it could be setting variables that are late to this area and that you don't want that what time is it they can walk is that programmed in on top of the terrain or is there a certain height the player can't walk up so that is all through you overlay fruit the tile properties so in f4 mode there is ability to just map and down blocking so if I were to click Add and then I'll just leave the Train open if now so if I

[1:03:20] then go over to the ortho mode so I can see what the trainer's and currently the player will just be able to run from here up to there without anyone be able to stop them why did I not see anything that oh no you need to select something

## 1:03:36 — Finishing building roofs

[1:03:36] okay yeah they'll be able to up there to there anything can stop them unless there's some blocking so now if someone tried to walk from here to there but it you know path around this and that's essentially how cliffs that sort of made just sort of go along partly we don't want to walk and then you know slowly block off this is already a final final Hill yet they say I'm not gonna keep there and I wouldn't make it that caught it right though yeah that's essentially how we decide whether a play can walk there and can't walk there you can also see it here on the lumbridge map so this it's blocking

[1:04:06] properties all over the river certain scenery over to come to walk through a wall you wouldn't really said much purpose if you could walk through it so walls are blocking by default as there's any scenery so trees you want to make sure they block walk as well as blocking range I've seen just because I'm something you can't walk for it doesn't necessarily mean you can't fire over it so things like a low fence you might be able to arrange that goblin over there get your coins to get through the gate or perhaps maybe like a table or a stool maybe you want to lower this man and a fire cast him before have a

[1:04:38] reason you can do that as well so yeah there we sort of decide the blocking ourselves there isn't any like hard limits for what train one can walk up however it will starts like a bit strange if someone's on like an incline like this and it's just that there yeah might break the break the immersion just a little bit sweet let's get back into creating the environment this place so this give the come out of ortho mode or 3d human should I say and and some give

[1:05:09] this a top a roof as you can see I've still got my blocking selected which I don't particularly want someone gate remove that so you just have like a little dialog box here where if we can put this different properties properties we have available are locking removing roof not low detail and invisibly so I went over those briefly the beginning just to do again map square blocking of the blocks remove roof signifies that you're inside a building so you should selectively Ruth roofs if that's such a set if that setting is chosen not loaded on my not

[1:05:42] low detail is a nod thing from the past when we had looted on Heidi toe and then this below is just so if it's blows use for like on taller structures the way you want to see all at once so oh I

## 1:05:53 — Environmental effects

[1:05:55] think I'm like palm trees and crammed yeah they're actually mapped over three floors I don't know why I have to think about it I can just take you there yeah okay it's gonna bring me even okay as you can see this I said here is the trunk of the tree mapped on the first floor and then we have on the floor above it another trunk slightly higher up and then finally the canopy at the

[1:06:26] top so this is not liver three floors bay she had group roofs removed and they didn't have the visible oh setting on those upper scenery they would be removed and suddenly your entire tropical rainforest would become well your palm trees will just become stumps and that wouldn't that won't be very good with it still won't have that visible oh forget here you can see the visible is simple they're placed over the top they just give that let's make it so it's always visible and it's using other things as well it's not just trees

[1:06:57] it's the statue and crane done that way I suspect is so if you go to Radha wait for maps quaalude hope I clicked it let's double check okay thinking about it let's give that time to think about it and while it's doing that I'm getting to go and look at the chat audio is a location in the mapa de audio is so we can with a lute no floor

[1:07:29] decoration so things like grass the map down audio than that as well such a soft area effect and sort of that no unfortunately the software is night before it's an in-house tool for Jenkins product products um doesn't look like it like me opening up cringe so it's gonna have to wait for that to think that

## 1:07:48 — Q&A Session

[1:07:49] through a second bit school we can answer some questions while that is going on heading off to sleep Oh have a good night paper I'm staying safe down there in Australia yeah you understood what is below yeah is it it's strange reason the strange reasoning why you'd want to is saying with like Oh another good thing so if for instance I can I should go back to my mouth now felt damn friend it got me so with them so just imagine the

[1:08:21] wall the way I put it that I want people to walk across it now if it's blowing if it's blow would work if you want to walk across it so I should be fine yeah if I wanted to say currently we got the walls of the young for the outside walls you'd be able to see inside them so if I didn't want people to see inside them I put that his blow on but am I getting the way if you want to actually go underneath her get so she taking way too long now I'm kind of thinking that maybe perforce is thinking about it and doesn't want me to have that file for some specific reason actually it's

[1:08:52] probably okay I'm just gonna have the way let's go we have we have plenty of questions you would create my you would be able to make punch maps if she could F Theodore I agree it would be cool to see what the players could make how was quarantine training yeah it's gonna write not really left my town in about forty days now it supposedly strange but yeah we

[1:09:23] were all in the same boat right [Music] so you want more more these little streams yeah I'd love to do more these dreams they are they also they do take time to set up and can't do them all the time but yeah I definitely do more this is my first one for a good year in a bit say that is definitely something I'm interested in doing more of gonna be right now that this isn't responding to you me and Tony Shore why it seems like I try to load the the middle of current

[1:09:55] and it's taken a while to think about it so you can't really you can't see the loading bar that I'm moving around the screen okay I think it's 40 days I'm not really sure the exact number is but yeah

## 1:10:10 — Fixing map errors

[1:10:10] I suppose yes those are Ricky numbers oh there we go doesn't decide to think about it thank God for that and it also gave us cringe so it wasn't often all see as you can see here the on the bottom floor you can see the tops of these um castle walls and you'll also see the entirety of this unbuilt statue but you can't see any of the building up over there but then as I move up those um start to come into proto into the focus but those down and the reason why that works is because there's no way of going inside these walls so there's never a reason to

[1:10:40] remove those roofs if of course sorry if of course wanted to go inside there so like over here you want to go inside this building we can't visit below that it's yeah that's the the complexities of its below and honeying got a link below yeah well yes we'll get to that it will make a lot more sense when I'm actually creating what it's for which will be this bridge out here so how are we doing so far I do realize that this doesn't actually line up and if that's annoying anyone's OCD but it's kind of annoying mine but

[1:11:10] it doesn't really need to line up I mean I don't need everything to be all fancy and neat necessarily anyway I'm trying to throw in some I mean there might as well put blocking down there unless we want to go inside those that hallway but I can't think of any good reason so am I so just leave that blocking enough now makes it look a bit more interesting as well so we could go inside there they couldn't could use a little storeroom well come to that in the future when it comes to

[1:11:41] it let's look at the chip some questions [Music] thoughts on the asymmetry of the mansion oh I hate it so someone's pointing out this over here I think it's this mansion oh I try to load a map score again that could have gone incredibly wrong yeah this isn't this is annoying obviously it makes sense they wanted to put a 2 white gate here next foot one white tile walkway it's it's painful to look at their

[1:12:14] radios fix the pension then if I could fix it because I'd need to add it to the street oh I suppose I could fix it locally it's just I'm using the copy and paste feature here just to show you what it could look like and there's a slight digression it's getting to me so I was gonna throw this here so what you could do is you could remove that one actually this just looks wrong especially just remove the large diagonal ones that guy what the

[1:12:49] five let's fix the terrine as well oh I have blocking on still don't one that be blocking that one's blocking yeah let's keep it blocking I mean that sort of fixes it I'll say the gate doesn't line up now the way to fix the gate would be to I mean replace it with one that's one by one for a star oh if I even needed even why there is a gate here I mean it

[1:13:19] could just be like that right there's a request evolving this mansion I don't remember needing to go into it any other came here to kill those dogs make a pick again yeah I mean obviously that could work well thinking I'll see this this fence here is currently used I just bring them back as well I did this fence here I could be turned into there just like two posts with the gate in the middle or what maybe like oh this is where he won the gate to open because the gate can't open halfway through a tile Ivan needs

[1:13:51] to be I mean first I was thinking of just paying two posts here or the gate in the middle but then if if that would be good enough make all the fences gates

## 1:14:05 — Stream intermission

[1:14:06] I call defenses gates okay it's a strange suggestion what's this gate cord this is metal gate closed so we have this cool feature we can find and replace and get close left and I could make I could do that it's doesn't look good that does it then doesn't make any sense anyway this is a nice little one nice little distraction actually got past four o'clock and I didn't even

[1:14:36] realize I was gonna do a little break there and figure out where we're at it's now quarter past four so let's do that now hydration and also put the lid properly on your on your bowl I'd be good advice for me fortunately no problems didn't spoil any water let's get rid of our Dwane people are laughing hopefully at me looks like Smirnoff no just a bottle and just war

[1:15:08] good old hitch toy [Music] it's in a very strange bulb I will keep it out it's got this light rubber top yeah it's gonna weird bit doesn't leak that's why border cuz you know I didn't leak pilots on the back as they commute to work okay um so what if I got done so far we have so we have our main fortress here I get for the balance on it that's very silly in fact that's annoying me so

[1:15:39] let's do that now as I talk about what we've got done so far okay just like that use the right floor it's just quickly pump deep down here so I was trying to do this entire stream without saying the

## 1:15:54 — Reviewing progress

[1:15:54] word plonk and I said it is a strange word if you're not British I think cool Swift let me get me got Bauman's say we have our dinner pounds over here there we go let's put those Oh let's orientate them properly great so

[1:16:26] we have our mean for here we have a mountain to the side here sort of natural for occasion I want to get a path along here at some point and maybe have like a secret way out let's take away in because you know let's gotta have these the situation with the notes and you're the main entrance here and then we've got a river here we're gonna build a bridge so we don't do all that and we have an hour of 45 minutes I think that's sufficient I might spend a bit less time polishing the the the very outsides of this this map but that's fine we have got good time let's

## 1:16:57 — Adding wall battlements

[1:16:58] see where one's looking forgot a corner oh no did I forget a corner I know oh no too fast so yeah it's a lot in the past actually so what happened there is we have um as you can see as I pain has turned up blocking off because I need the blocking money more may change so yeah so as you can see here as I map them down it's what gives like an a white outline towards where the dev layers and this is to help say if I was

[1:17:29] drawing a black oval right onto a black underlay even really be able to tell where the end so we have this cool little feature to help show what that is and it's yeah as you see without it it looks like that but as you see what that turned on it it gets a hot what makes it quite hard to find where you've actually put walls so I managed to miss the fact that I didn't put one there and unfortunately causes some cringe and I apologize for that as well here miles up at the posts in as well oh they're the wrong posts actually that's not a cool mmm other name maybe

[1:18:01] not this is another yeah let's just give aways actually because they're City but they could be holding up her roof say potentially put a little well maybe some straw roofs on top of the little straw only Victor put on that one yeah well we'll see what we're doing no halo backs then just get to the top of the map again oh I should put a roof to the barracks yet and those people are going to have well if it rains it's not going to do them any good is it so let's give them a roof and back to

[1:18:33] the battlements sweet so yeah we've got a nice a nice range of sizes here I'm kind of tempted to bring this down a little bit although I do I might not actually use this the the first floor inside the fort as like an actual floor it's a quite like how open this is I might like build build like a gallery around here or die so like a central

[1:19:03] location here we decided what building what sort of rooms to have inside the castle yet what is the chat saying good thing if it rains at school it's yeah good point yeah I suppose I could just leave the roof open I'd have to just deal with that suppose if it ever starts raining well they can just be enjoy the fact that it's finally started to rain it doesn't know that you're right it does mmm put snow in

## 1:19:31 — Terrain painting

[1:19:35] I did not like the person he made the Sheep request yeah I think a lot of people can relate there's a they said that this sheep sure he didn't like to hear to listen do they okay so we've we've got the fort we got the the structure down we saw have a good idea of what the area's gonna look like however is such a tall gray at the moment and it's looking a little dull so we want to make it feel a little bit more well just feel like the wilderness we want to sort of have some so yes northern viking feels to it and some also some trophy so let's get a bit of

[1:20:07] color in so i'm going to go into a train mode I'm gonna look for some mountain color so that's the color of mountains it's like yeah whatever that color is a sort of dark you know it's like a saturated brown get down to the bottom floor I'm gonna get back to 3d view so I can see where I'm facing it I'm gonna slightly put this on the mountainous area here so bring that out so it looks

[1:20:39] a bit brighter now sort of stands out a bit more that's quite nice and we do the same with the water as well you don't really generally have grey riverbeds they're usually made of mud and they're doing quite brown so let's Crump some mud contact mud that's actually quite nice Brown oh that doesn't really affect it too much so we might want to see you have a bit more of a drastic impact that maybe that's me

[1:21:11] that's too drastic that's less we can you can use multiple Browns we can blend this out and say how does this one look and it's a bit too saturated in fact maybe Mountain let's go with this one let's just use it a lot less and less of some doesn't won a fight for the need outside maybe maybe we go that sort of controls it a bit more so she can see the colors there

[1:21:43] this is sort of how we control that you

## 1:21:45 — River refinement

[1:21:47] have the Browns haven't quite a heavy effect on it so wait we can play around with it yeah under they fed let's get the talking with us and go over all and then get the lighter one send that for the middle you can't see it so what I'm gonna do is turn off overlay further up so currently we have like feebly to toggle things off but you can see that I

[1:22:18] can hide all the overlay to help me know where I'm putting this mud see about sandy that's got slightly better blend to it now of course the river is still very young jacket at the moment then we don't want that and I also kind of want a slightly straight a bit of river right outside the UM the castle so let's get back into top download get to the bottom floor and turn my robe back on so I can see it and it's just like a little bit

[1:22:51] so when you're making a bridge I feel like it's always better to go from a nice straight edge to another straight edge because if you're at like an angle canna it could make the height mapping a bit more difficult so it's just me and what I'm gonna do now is immune to lower the the water to the lowest setting see there was a wait yeah I want to do this manually because the other way is

[1:23:21] doesn't always work um so a height map oh don't want to put that down we want brush strength so I'm not used to mister using a 4k resolution so everything's a lot more square spread out and I can actually I don't have to like zoom and scroll bars but I didn't really believe that my uh my internet was gonna really be able to stream 4k say I went down to 1080 so this my brush size my brush strength so I'm at brush

[1:23:52] height of 27 like why don't you see brush I why is that okay I'm trying to get out manually there we go f okay fly one say that's not good that's telling me that that's oh I think I won't increase that's why you need to use height value yeah it's my first thing in the map editor yeah it

## 1:24:23 — Bridge construction

[1:24:25] feels that way sometimes okay now I got my slider that was like you've already I that didn't know where it went okay let's move that down just one no zero and then there we go perfect I'm sure that make no sense to anyone else except me it's cool okay now set the UM brush up to work with rivers so essentially I'm just setting it to the lowest value plus one and I'm just going to go over all the water and push that down just say if he's probably a slightly bigger brush save me save me some time you'd have to be too precious

[1:24:56] with it at this stage we just sort of want to get a or a feel for it so we just want to make sure all the water is flat and there's no lumps let's check my posture don't want to be slouching check the what my making I'm just making a small little environment got another or halfway through now and sore toes in' through the straw polls we did earlier

[1:25:27] so i've set the scene got a mood for its and themes and the theme going with is sort of arctic so it's gonna be cold it's going to be some trolls involve up some troll with mountains evolved and some viking themes involved as well as some wilderness themes as we can see from the castle or fort I've built over there let's just clean up that mapping there's a bit flatter see they said we're gonna build our average is quite close to the edge of the map square not

[1:25:59] ideal but not the end of all time just look in the wrong place it's over here is that cool so how big is this we have it's even this out a bit it's best to get your starting point from quite a flat ground because bridges are kind of tedious we want them to match up as well so let's get this at the same height as well its might be I make this River a bit smaller so I got a bit more room so let's just just copy this area had

[1:26:34] everything selected and then I'm going to move over by - yeah should be sufficient and even a bit and okay let's get back into author 3d and fix what I just did yeah see as you can see here because that's part of the next map square it's not letting me um lower it you know there isn't technically another map square there and then what I can do wants overload it I could just use the

[1:27:05] hold shift down and I can just smooth the edges so it doesn't look quite so so sharp hopefully at some point I will come in and smooth out the actual train it's the shape itself which I will show you one cipher got the bridge done because I feel like the bridge is gonna be quite quite a cool feature I haven't also something realizing that these walls aren't quite as necessary as a fortification now that that's officially a river here it's actually quiet so I good place for a fort really

[1:27:36] before oh I planned and I didn't even need to okay let's pull this off I'll plan to this town actually might have a path

## 1:27:47 — Adding NPCs

[1:27:48] that leads down here that would be quite cool maybe even like a a side gate as well could be built there bleed out over there into the world let's say scrape those down as well still that one I'm a very very um OCD about having non flat water because even then it has this off horrible blend as well when it's got too

[1:28:20] much other a variation let's have a quick look at the chat troll troll troll well it's as for this is just it's just a bit fun it could by the end of it if there's something that we could use for a future update I'm sure we will it could be used as a potential LMS map if it ever comes to it it could be used for all sorts of things but it's just mostly just a bit of fun collaboration to show you how we saw how the hell them habitat works and how buildings are assembled essentially as well as the

[1:28:54] Train and all the different features that goes in as you can see we start with nothing and now we've already got a nice little fort we got River and we have our Bob's keeping us company and Bob over there on there and also Bob I think it's inside the wall now AJ stuck there forever now let's just leave you pop in there I thought I think Bob's probably a bit bored so let's give him a friend what do

[1:29:26] we have there got a bobcat that's a bobcat maybe game is that a bobcat yeah it's close enough there we go Bob's got a bobcat um speaking of which my cat is having some food she's nice and happy down there although it's probably no because probably was asking for a tree earlier and I just thought of it in order and cool oh yeah I'll doing

[1:29:56] the bridge sorry I got started give Bob a Tebow I'm not givin Boppity boo be silly was he designing what we're doing I'm designing a so the things that won the straw polls was a Arctic tundra area so it's all climate by him for the structure it was them a fort and then for the final one which was characters we're gonna go with a an evil zemerik and vibe to it so it will get a little dark 11 being a zemerik isn't just I

[1:30:28] mean I feel like people photos I'm I can't just purely evil right they gotta go have something they have some sort of reason why they are that way you'll have belief in themselves right so I'm sure they aren't just you know the worst people but there won't be the best

## 1:30:40 — Creating docks

[1:30:40] people like them say probably some form of bandit or whatever I've already got some I'm not making any config so wherever I can find in this long list of oh well not in this long list of cats in this long list of NPCs okay let's carry on with the bridge I'm gonna make the bridge with these assets it's not usually how I don't care about making a bridge the that is how I'm gonna be doing it all accounts to go out what do you want okay

[1:31:12] oh look at the chat while the cat requests the streaks gorac temple yeah that'd be quite cool we do we do have that oh she's going up on back to the bed any game if I move out the way you might be able to see I did is it possible to make a legit tunnel without the map it works I don't

[1:31:44] know what you mean by a legitimate tunnel um I mean it ain't likely yeah but if you want the the roof of the tunnel to be blocking as in like to know to never go away it might be you might lose sight of a character for a bit and then if that's very good design poor hole I like borehole in the mountain I don't if that's the same person that was talked about tunnels been a we definitely can't do that the only thing we can do with the terrain is moving up and down there is no way to cut into it

[1:32:16] so speak there is ways to make it invisible so I could for instance if we go into overlay mode and I find myself invisible overlay happily titled look usefully titled invisible sort of thing and if I put that down that will technically cut that hole in the UM the train that you were looking for but that doesn't really mean you can go through it you still walk across it so yeah you can sort of if I were to just do that you can sort of see through it but you

[1:32:47] can't be able to walk through see that that is a definite limitation undo that I studied Oh is this place this place

## 1:32:56 — Detailed decoration

[1:32:57] doesn't have a name say this is yeah it's just a nice little nicely old nice little fort was with a river outside if at that river looks a bit too nice for this area right I did say it was temporary I can do some find her place let's get the gun G water up guns you all say yeah we gay that that makes a lot more sense you can't have these Americans have a nice clean water Kenya

[1:33:28] they'll have a reason to be annoyed okay let's this blending this hype my things a bit dodgy over here so let's just sort of fix that up a little bit with another map so if I were to open up another map square I would be able to see this river here on the edge here if I'd line them up properly and then yeah what I could blend them quite quite easily but I only want to be moving between two mini map

[1:33:59] squares for now mostly because I already got it set up to work that way I didn't seem pleased maps out beforehand which is a good thing to write down a fault of future streams cool that's a nice looking River now let's start the base of the the the bridge so I'm going to move up to the floor above and I'm going to take some terrain and grab just the black I'm just going to draw a three by three wide

[1:34:31] block across how's that lined up it's not quite where I want it I want it to be don't it line up with the gates yeah yeah my OCD is telling me yes so as you can see we have a bridge this will be used as the bridge as you can see currently you want to go onto this bridge is very strange like a bridge it looks a bit over it and also to step up his own yeah it's not great is it so we're gonna do who's gonna make these meet the floor so we get to height

## 1:34:57 — Adding wall damage

[1:34:58] laughing mode and we're going to set to start the bridge down to zero or in this case one because that's the lowest value said you can see there it's almost there but do it again there we go it's all flat the same thing for the other side perfect so we have a way across however if we go down the floor the bridge is gone while if you create the bridge on the floor above it's not really very you stir so this is where the link below comes in so we're going to go into the tile properties and want

[1:35:30] to turn on link below it's this yellow triangle like add and now when I paint over it puts down those little yellow triangles and now what this is telling the engine is hey this part of this floor needs to be on the floor below now when I get the floor below there persists and you can happily as soon as you get to this tile here you're on it well yes and you go here it will come on to that floor technically the floor above and you can cross the bridge of course this bridge is a bit dull looking

[1:36:01] it's just sort of you know an empty void moment so let's give it some properties let's do that with seam I could do with these walk its first will I be able to build there's a question so it's gonna be a little easier out of water mode so when we go back here get down the floor let's see if this looks like when I build it like that that's kind of working as you can see are they I can

[1:36:36] only see one part of it that's weird that's actually yeah okay cool just lens up it myself apparently a type three looks like a type one when placed underneath link below if I don't even think I should really be pen type ones under there how much did what take force that might look a bit better here we go which to use posts across this river so it's 3 by 3 1 2 3 3 it's 3 wide even so we got

[1:37:08] those there obviously doesn't have much depth to it but we could solve that a

## 1:37:11 — Adding wall props

[1:37:11] later date if needed let's change the color I don't think that she needs to be quite so wide so you can lower that by 1 black isn't great because it's pure black and we want it to be like a dark green let's give a dark stain that's perfect okay and now let's grab my balance and they will make good also to this bridge like suit one man's varmints as another man's

[1:37:43] low fence low wall in this case she flipped these rounds to they take up more of the edges I mean is under the thickest pillars I would probably replace them with a little bit more a solid fide one in the future but that is yep there's a good way of I just showing the basics of how a bridge is made say yeah essentially you met on the floor above and then use some wizardry to get it on the floor below and we got

[1:38:14] ourselves a bridge outside our 4 that's what come together quite nicely oh I pressed f12 that was a mistake did you see that doesn't it like it that's good cool let's add a little bit of polish to this river because the moment as you can see it's very square it doesn't a very good so this is a painful process of smoothing of the river with different shapes however there is shortcuts to make this a lot easier so I'm gonna get on the shapes as you can see already I've been painting it down a lot of just

[1:38:46] solid square blocks before we go on let's just turn off link Blake's or they need anymore and let's get the black again so it's a bit easier to see so we have a fact let's turn on the outline as well that makes a bit easier so we got the first type which is just the square and the second one which is diagonal let's get a bit closer down here and then we have so that's a diagonal at one tile but we also have a dying over two tiles but see that requires two different types so we have the first part and then the second part and

[1:39:18] fortunately we have a little tool that just has those pre-made so we can for instance take this shape I can kind of pick the water and then I can just start smoothing this out like say so I want to

## 1:39:31 — Final scenery placement

[1:39:31] use a mixture of um different shapes that I want to just use like two diagonals on one diagonal so it gives it a bit more of a natural flow and that actually looks a bit rigid dursa it's just a bit nicer I'm gonna spend too much time polishing this it's just to give you sort of a general idea of how how the rivers turn out so smooth it at the end and done sweet that's one side the river done one side of that side one one part the river done so I say what's

[1:40:03] the next part that was it looks bit strange I mean I've try not to go into too much detail with this bridge with River even but I am a bit of a stickler for neatness okay round so what is that scan

[1:40:46] or the question DS any of games movies books for inspiration when creating new areas oh that's a great question I do as you might have told could maybe tell from the bookshelf behind me I read a lot of books and I do have a problem where I just generally just read fantasy books and yeah I take out qualif inspiration from those books you didn't maybe thought that that maybe books would be the best place to get inspiration from given that it's not very visual but actually gets your imagination going a lot better then just be sharing the image because it

[1:41:16] describes it to you and stating oh oh could that look like you know I say that's the only where I get my inspiration from I also have this really cool plug-in which hooks up to art station so whenever I open up a new tab it shows me a really nice piece of artwork and that's great for inspiration as well fantasizing about what you know how the areas could look so I've got to point out some series back here I've got like some of us a Fire Blast The Wheel of Time Dark Tower all these

[1:41:47] quite quite impressive you know big fantasy novels okay I'm sorry if my breathing is quite loud that is a concern of mine if I just

## 1:42:08 — Final walkthrough and closing

[1:42:09] made this further away from my mouth but I worry about not being heard at all which might be worse but I'll try to breathe less some just a sense it Mike yeah it is I haven't haven't been running well so I went for a run was a few days ago sweet have I read berserk I have well I haven't read berserk actually watched per zerk I don't don't really read the mangas but the enemies

[1:42:41] are very very good just stop breathing yes simple right then we just try that for a few seconds okay I think that's oh no we still got this corner today let's quickly get this Britta's River I keep running out bridge some wise across there that's for sure where am i good

[1:43:14] just again all the shortcuts are looking at them doesn't reach out because it's a muscle memory at this point does that look good mmm weird take it straight there we go Oh perfect cool as you can see there is still a little bit of shading that's going onto the young onto the river there which doesn't really look ideal and we can reduce that by just blending this off a little bit so as you can see

[1:43:44] as I what you don't want to do they its make the less flat so it's just slowly blend around here okay you still see a little bit there okay I just want it's like awkward shading between the train and the over they either or the river just want to reduce that as much as possible oh and lean back as well fix my

[1:44:21] posture and this side over here it's um it's quite bad over there as well although it's towards the edge of the map so I don't have quite as much control yeah it's fine I find that a bit now it's in that down oh yeah record five if my uh hopefully my connection stays quite strong but I can imagine maintain it's gonna start to choke at some point that's the UH as it

[1:44:52] gets a lot more busy out there let's find out cuz that looks a bit silly didn't it yeah that was all it's all stretched up there we don't know just blend it a little bit cool so there we have our finished River I finished River I'll smooth it out river so now if I go get the top floor and again so just as a quick reminder this is like a just a little bit of a fun mapping collaborative project that we're doing over the next few hours really are over

[1:45:25] half by now the straw poll what sort of direction you wanted me to go in and we decide on sort of like an Arctic sort of wild you know Viking esque space it was going to be a fort which is this is the fort and the characters are going to be quite evil so that is where we are going with this I want to start decorating this central part a bit more because this is feeling a little dull and I'm very much thinking of the time that we have left so let's

[1:45:55] first of all go back into top-down nude nude mode and let's make this entrance a bit more grander a slightly larger doorway because three-wide is much better than one pardon I'm just gonna get a rough path in here so we want sort of a central core area here courtyard area but I don't have too much space to play with this will be quite quite careful I never actually put down that furnace did

[1:46:26] I I'm just very very easily distracted okay let's grab a furnace quickly we don't need the blast furnace this one looks quite nice but we shouldn't use that one that's just generic generic furnace there we go fences are quite big to be expected yeah it's fine it fits in that corner quite nicely and then we can have an unload it here just sort of building out a fancy little you know blacksmith's shop there

[1:46:57] and you kind of want to have a nice image in this area so like a straw roof but good first we're gonna work if I want it I mean I don't have time to replace the walkie at this stage say yeah we can maybe even build like um some more little houses around here make it feel a little bit more so like that this is sort of four owned by the you know person that self rule make like a baron and maybe even push some houses outside here just like little rundown huts and stuff like that sefa look at that Opie Smith remains a P

[1:47:29] isn't it yeah you can Smith jr. use you if you should furnace and earth and it'll at the same time happy handy wouldn't it but given that this is just four four four themes it's not too bad it's important if obviously this goes in game and if it were to go in game with obviously fix up a little bit maybe remove the anvil or make them in an uninterruptible preferred let's do that source stuff let's get some set decoration so the best decoration is crate crate is life so let's just start

[1:47:59] with those two yeah just go with yeah these ones quiet yeah how do they look yeah that's fine cool we've got some crates let's just put these down so you got a variation there what you have once that they are differently color which I don't particularly like that's not the world my stream is where's my - I assume what ashes a time as we should be yeah okay

[1:48:37] time for a question what's your favourite piece of content you've worked on Oh laughs this a lot recently what did I say oh yeah treasure Trailz that's always my favorite thing to work on oh it's always it's one of my favorite things to work on it does they might just remind me enough the first thing I worked on because it was one of the first things I did when I worked at Jagex but just the the project it's quite nice because it's very this mixture of lots of different styles it's just generally cosmetic items and you go to read it in social media and get some cool ideas from the cuny and then you

[1:49:07] just get to go wild ready so it's quite fun other music stopped that is not good I wanted to figure out how to get that back up if I just gave our then every stop the musical I'm going to check give me a second no--but anyhow okay are being told how to do it just bear with me one second oh wait I didn't actually do anything

[1:49:39] did I yep okay I know why that didn't work why just tried to do think that's done it maybe maybe not this is a great stream he's already saw

[1:50:10] that I was no I just realized that Achilles transition to this that does not restart the audio that's annoying alright that did restart you're dealing no I okay I think it's working now it's good omen that just sounds stupid for a little bit now because I was listening to my delay which is never good cool ok let's just look at some questions on

[1:50:42] there [Music] would it be easy to add until he shortcut to front of the wall on the north side there oh for sure though I mean for sure if a developer gave me the location to map down then yeah it would be very easy I could just do but bank that's there but yeah I won't be able to program that right now but I could certainly create an area where the what you said to the north but there isn't really a water north maybe this one to the south yeah we could um Gretel would

[1:51:14] work quite nice thing but the locations have to be set up specifically for that because the way the grapple works is they actually build this built into the location because otherwise the rendering wouldn't really work very well so you've actually got like a piece or more kit with a grapple that sort of goes over it attaches to it and then you climb up it we could do different ones this place like a like a squeeze through it would probably be a little bit easier to set up another question of someone's doing a medium clear right now

[1:51:45] good luck for Rangers be interested to know if you've had a new year and what not be around I sure like what when I got my Rangers by I think I wrote clue 250 around that see ya not great but not too bad quality inclusive growth yeah to go on from my favorite project work on I also really like doing like the activities will like this goals and in planes just on my favorite content say maybe a bias reason why I like doing

[1:52:15] please close and like making the result that the rewards okay so got this crate spy didn't like them because they're two different colors and that's just not enough do we have we have like a million crates I'm going through them all and trying to figure out exactly how many we have I am the reason for a few of them so yeah we need to sort of give us a bit more

[1:52:45] consistent as you can see here just came through all the different crates we have various different styles or all very different oh and craters not quite crates but yeah that's quite a nice color actually it's quite dark as well I mean I suppose that isn't the name perfect are they actually match that would as well ish yeah almost see a crates and also barrels are a great way of adding scenery and quick

[1:53:16] character to an area so what sort badly one oh when ice broken on and then a complete different color would they they kind of want some parity there so that's actually find a about that one yeah that one looks actually how does the AZ in barrels look remember there's there's quite a few options for those think she's in quite bright actually there's

[1:53:51] just ones with the type of one without and then there's one stacked the different I really like mixing wood colors only there probably will be some mixing of wood colors here because I'm just using ice it's from all over the place but generally after I done replace done that I would then go through and make sure this all all matched up but for now we'll just sort of have to deal with whatever mix-up want to remove all these extra extraneous bobs if I'd listened to leave one inside there just as a straight and yeah we feel up there for that one

[1:54:23] if she's in the way at the time we needed to put down some barrels so given that this is a blacksmith people want some blacksmith related scenery not just an anvil I know and a furnace but we probably want some things on the wall fortunately the place in varrock is a good place to find some inspiration so let's load up the farm maps where do I do that let's look over at some questions [Music]

[1:54:55] he mowed West are they dirty squirrel Culliver and working there is with dark Maya and the helots poker you will be able to unlock a a new color of the squirrel what that look forward to you right [Music] let's take a we loaded probably loaded quick with you didn't know she was paying attention coop so we have the furnace here in varrock there's some nice scenery here I'm going

[1:55:26] to steal so first of all we have a pack of a pile of iron bars that's cool let's take that we don't need remove anymore either way I've got a specially opened of course let's just put a few stacks of bars there else we got we got a leave a lane that is what the greatest description ever three don't believe I don't know everything you have to prove the lave I already think we need to leave either [Music] go away leave let's get something a bit

[1:55:58] more interesting like a workbench yeah you different the workbench so never late you need to work [Music] yeah you want me to the clamp to be on the right side we did this moved analysis couple more room I also realized I I was yes remove this that it need those anymore there's also other shapes as well but I didn't mention aside from the two diagonal one that's also the yeah I'm jumping to a complete different thing again it's kind of my

[1:56:29] brain can't really stay on one thing at once just the way of things see I've got this off internal corner here yeah I like these because if she put them into a shape of four and make some nice Ardoin star and then you've got the up self out so the atria my curve says makes a circle yeah and then we just have a half tile size so much like theme one tile you can also do a little color overlay off half tiles we have filler as well so

[1:57:01] we have do you like diagonals like that as well I don't even know how you would even you know we didn't call those yeah it's just to help making um paths a little bit a little bit less grid based and then we also have these quick path features as well so what I could do if I were so pleased let's figure out a path color first let's go with mud probably the best thing there we go so we could make a little courtyard

[1:57:34] quite quickly change back to one just for the inside yeah some more shapes that I forgot to tell you about design some new range gloves yeah especially not had rain for a while but there are certainly reasons for that some question

[1:58:05] about the power of range at the table moment I won't get into it now because this is just an environment design stream not so much the weapon design stream but yeah we definitely thought thinking about it and we've definitely pitched range the new range gloves in the in the past I would say as an artist gloves are probably the worst thing to sit down to design because very little to play around with when it comes to on characters hands in case you noticed they really have and switch stuff like

[1:58:38] you know fists while my making mr. muffin I am working on a little environment it's not necessary for anything specific it's just called ol collaborative stream that we're doing sort of the start stream we designed we decided through a revised straw poll what sort direction I'm gonna head in and we decided on a Arctic wilderness really no from Nikki in the biome climate area sits latina cold the structure itself is a medium-sized

[1:59:10] unfortune and then sort of characters were going to fill in here are some evil starters Americans so that's actually a good segue to giving bobert a few more companions so let's just suppose they're not chords and a car they relate chaos - its chaos

[1:59:42] no I'm not on empty scene you walk without help there we go come Suffolk asteroid let's throw some of these guys down you don't want too many it was just for to have a nice mixture actually want some lights as well let's just go some dark warriors [Music] maybe gay this one [Music] warrior there we go see I'm gonna use generic mobs I don't

[2:00:12] really have the ability to create proper conflicts for NPCs in the mapillary alone don't want to be jumping between script files and it's not really that entertaining to watch nothing really visual to look at so it's gonna throw down some characters unfortunately all characters I saw face south by default they do slightly idle though so there is a little bit of a pond there um yeah there's a few those let's actually put actually just throw these lights outside they sort for like the guarding the area and maybe like a few in here I've really figured out what they much doing with this so I probably

[2:00:43] should as we only have an hour left in fact that's good point let's disregard in with that we've got a few characters in we've given this a few more props if I let's give it a few more Wars yeah I'm just dumping for everything this is kind of how I how I decorate my scenes anyway I just hopped between parts until it's all looking quite nice let's go back Farokh what they got on the walls we have some first aid and some hammers the up panels that's what we need I don't think the Americans are too bothered the first aid they say go into

[2:01:14] you as you can see that it's sort of in the wall a little bit and that's because it's a piece of wall decoration and it's trying to occupy the same space as the wall someone have to swap over to a type W which just gives it that slight bit of lift out of the wall so that that's nice day you can't you just receipt that but it's just little details that help else we got we got a jar there's so many different bits of scenery every even got a core than a barrel that's quite cool we can put that it's quite cold even

[2:01:46] should I say let's put that down in the corner there there were some barrels yeah that's cool it makes sense itself a quick looking for the chair extrema surface if there's a market and so I'm sorry's I'm reckons I mean what can I say I mean they saw only do they want to be treated so badly so rate did nothing wrong okay

[2:02:17] if you think that tranzec in there somewhere earth then if he'd really matched the area that well semi warriors and the said of my yes and well they look like early the runners honor they're the guys with the arm yeah these guys they do look cool let's put him down let's get them inside the cup yep big I wanna put

[2:02:48] his guys in cut inside the castle but for now so I can remember I have them here oh that's weird listen that guy he's wearing rock shell and spined that's been Rico little a dragon that's interesting no he's got a split back and Henry looked this guy's in detail for what for a while but yeah he's wearing recolored split buck and he's very colored like Viking armor well I'm a tree like from the gamma same thing

[2:03:19] hey kids let's have so yeah I said something about this being a gallery at the beginning so let's actually show you I mean like that so I want the steps to be in the corners then if it needs to be in every corner leveraged a few of them this floor as well is a isn't very good so let's change all the instances of the black and early to dark stone because it just looks a little bit nicer levels sweet there we go yeah definitely

[2:03:53] don't want the gallery to be your stone they may be yeah let's cover that for now we can change that later still got the black site did mhm cool there we go so this is what I was thinking you can sort of add like a walkway around the edge but leave the central part quite open I think that would look quite cool and let's just use the battlements for now on the outside

[2:04:28] just to give that make a bit of room oh I think I'm gonna just delete some dwarf I did always be careful when you're deleting things let's get the corners in and not forget any cuz that would be cringe sweet and now this actually gives us opportunity to show some supporting beams as well so let's grab ourselves a post just have a basic wooden post maybe

[2:05:04] once a goblin maybe that works other wheels to be in that corner say yep sweets so I think it maybe I'm also noticing that I'm saying I'm thinking maybe being quite a lot so a banquet that's fun fun so we need a long table

[2:05:37] I'm pretty sure we have assets for that probably not good long table then like worries fortress 2 it is looking a little black forest fortress 2 it is technically a fort but once it's a fortress it's a bit smaller than that it's got this outside of wall yeah oh some lava could be quite good I want this to be able to feel a bit more Arctic so the moment it's got a mountain

[2:06:08] do we have a slightly brighter mountain we do see a sort of you can start to see it start to bring in it's not very nice Blin thousand but a fact let's replace that way of snow instead just no they probably called ice isn't it it is cool it's just through some ice up here yep sort of top that a little bit

[2:06:39] of a sense makes it feel a little colder and it means the building will pop out from the background a little bit nicer as well okay yeah already be able to decorate as much around here as I'd have liked but that's fine we'll focus on this um on this single structure and who knows we could to come back in the future for another design stream to finish this off we still have 50 minutes say plenty of time

[2:07:10] to polish things up let's look at another question the West is this the mapa de that had the really scuffed undo feature that I had to be rewritten it says so the previous version that Peter had that had that problem where you don't do and it would um it would just undo everything you've done in that mode I think and it didn't just do the last thing you did which he get quite confusing fortunately this this new method doesn't have quite the same problem we can undo to our hearts

[2:07:40] content if that took me quite a while just to sort of stop cringing over to I undid something yeah I'm over at that out and I'd actually kind of gone that that'll used to be a thing that's good how we looking oh yeah yep but yep got to stretch it again looking for a long table where's a good long table - I know there is one inside give me a second to locate the

[2:08:15] oh they don't have a knot around this a round table will that fit it looks a bit a bit chunky oh my god takes up most of the room it's kind of cool they it's the table from the inside of the or it's this tablet under this one are these the long tables are thinking of but not that color oh yeah those aren't specific B well they

[2:08:48] actually caught they actually caught a long table Wow I thought that was the silly name okay let's just take these for now we don't need them to be the correct color we can always fix that at a later date that big round table wasn't it was a bit much we won a central walkway right I think there might be too many but this castle isn't really and

[2:09:18] maybe this shouldn't be maybe this fort isn't really big enough for a nice banquet room like this maybe it should be a bit more personal see what we can fit let's get some see what looks like the throne they're not that through because that one is even then we need something odd so I'm gonna even this one isn't it that day was a very evil day yeah okay

[2:09:49] that's better say your fetch or other saying that maybe mmm what's the chat sayin what about Arthur's round table that might know I didn't that might be the same size of that one let's have a look I same as a similar Essex I know it would be oh that's very nice actually and it's a very specific table they oh

[2:10:28] it's the same size that's a shame I thought it is exactly the same size it does look cool I'm just thinking that this maybe doesn't shouldn't just be one singular room I think it should be maybe like can eat just normal tables like this towards the side neighbors one's just seen a bit too fancy space between them a little bit so this more butter if

[2:11:01] there's not enough space between me the throne and the chairs the tables and then the the doors and tables just coming straight into the dining room or a diner in the banquet room but suppose that is all it's used for and then we have as well [Music] yeah maybe I need to make this bit bigger I can do that so there's copy all that all levels how big do you want it

[2:11:36] so much bigger kick off a few things that need to fix and now school that should give me enough room now no too many pillars there we go that's a bit nicer a bit more breathing space and now I got the

[2:12:07] chairs in let's receive these ones I mean I don't need to have them all looking the same but for now cool so we have a way of walking down the middle still I've seen those on the outside start needed yeah that looks nice actually sweet and

[2:12:39] now let's get a rope should we use this one I made for the piano that was quite successfully other stews that I mean I think the gold is very summery in that the road is always replace it with one funny bear fitting early a day well actually that's a bit too bright isn't it yes let's get standard a standard rock I says drugs if but small thing

[2:13:10] exists there we go that's the look right there gold in Italy and pretty shiny does Eric Wanda night before sleep that's going throughout that so going to sleep [Music] whatever whatever Doby pleats yeah but what did a leak that's

[2:13:43] the question I might keep serif actually exists because I'm quite nice you're looking well actually those those rugs that that right there that's why one oh there's a blend in too much attention we can always do find a place afterwards if we need to [Music]

[2:14:15] I'm Bridge I'm just gonna quickly look over force and the stream now with this map reside there isn't a plan for it the moment it might be used in a future as a few Trail MS map if needed it'd have to be reworked slightly to for that to work because we want to really take into account the flow and the flow where players can be and also like different locations or so this would be a central location probably reduce the improve the flow around here and have so much blocking yeah I could definitely see you

[2:14:46] sits in the future but currently there is there's many plans it's just a little fun through our environment collaborative project that we're doing here we have another 45 minutes which is great oh I know it's the top there's got a bit of a bit of a problem stays fixed that up sweet that floor like that let's throw in some staircases so these are soon as you get between these floors there's a nice spiral staircase for the dark wizards let's use that one dark was

[2:15:19] its tower if I let's grab some dark wizards while we're here as well still you got that OS machine not a great spiral staircase because it's completely different colors let's see what it looks like first it's also too told as well no so I failed it every step of the way and upon to get my accident I promised these

[2:15:52] are accidents we wanted to be facing that my don't Lee although it doesn't really look that great with that father but post there I'm sayin a demon greenhouse hmm at canons to be at the floor I always found canons a bit

[2:16:24] strange in in escape and Oh makes soft sense we got pirates and stuff but always found the evil up a bit strange what can't want nice cannons we got a generic cannon let's give it that oh they are too white as in there the unit's too white not as in there - - I mean I saw it still too wide and also

[2:16:56] you're sort of firing into the wall just a bit of a problem I don't know how I feel about cannons actually let's just put like I can't even put the Maneka knife just for like two on the his roof and Ernie there we go we got a four warning shots fire few off and that's also killed some cannon balls because you know need ammunition right

[2:17:28] [Music] perfect some other suggestions fires at the corners and some torches that's for sure let's find a nice torch if I made any of these I don't excite so I don't really know what's before I just

[2:17:59] want like the chunk used one really Oh that's Stephanie on the home floor can sort of see that however it is green and I don't like that as green it's just for slate for us that's why strike candles

[2:18:31] how about a standing torch instead both scholarly fire that's one from brimstone don't know yeah that we gain for a few there's outside as well does that have to be perfectly symmetrical yeah it's too far from the from the wall

[2:19:01] day okay yeah so it's electrical accidentally don't think that let's move that guy over sweetie that's what we want to work on next let's look for some inspiration statues specifically it was a mark we could look for some Oh kid finds flanks maybe he'll some plaques

[2:19:34] use for the player in house it's some symbols [Music] I mean that's a bit on the nose but we couldn't fit some samurai symbols on that in fact while I'm here let's give this place on Windows say we have the normal type of wall we also have shuttered so let's replace a few of those so you can get some light

[2:20:05] ok put the bottle floors have them probably not the I put in their safety code Safety's space mounts that it looked like there ought to place together that's two three on the front oh I met this on the outside and they should be on the inside the default

[2:20:38] did you did it for all of good thing and pay attention I didn't do on the bottom floor hmm interesting okay it looks a bit nice and others oh and a top building as well I already feel I want to do that I had already thought about it if I there's actually no waiting yeah musashi yes do they feathers no wait up either if at these we're gonna be these are gonna be spiral so they can all at the top so I assume the entrance would be over here but that doesn't really

[2:21:10] work it needs be pushed up against the water isn't it so let's finish looking for a spiral staircase find one that is the correct color anyone else there we go Oh perfect don't that's for doesn't matter and it's still slightly too tall but let's see if that's a problem it might not be so now when they cut a hole in here oh I'm not gonna hole in there

[2:21:41] am i that need to select it first okay so now you have a holder let's grab the same location for the next floor I think it needs to rotate though so it matches up that's all matches up and then we want any top yeah like that and you have to get outside there as

[2:22:14] well there we go so there we go we have a spiral staircase or I'm missing a piece actually I think another piece fits in sort of matches up yeah what do you feel yeah I mean if I'd map the walls on the outside that would've been a problem nevermind what's the chat saying say

[2:22:45] someone is yeah definitely if you if if this was me it was available to the players we'd have some great creations coming in but unfortunately is too tight to our back-end systems for now but yeah if there's any other move on that I definitely definitely be a proponent for it this wasn't offer players unfortunately Sam Urick demands more blood stains you know what ask and you'll get we have lots of blood

[2:23:16] so let's just throw sand blog down to what they've been doing but it's but it's best fighting murder in the usual say I'm just throwing down a couple of blood splatters here around the entrance justice just like there's been a fight and it's a bit bit brutal actually yeah I could do that quickly I might add a few um well I am here decorating the floor is a good way to quickly add a lot of on polish to an area so let's throw down some soil

[2:23:48] we have like a million different soil types so let's just find a nice one that fits that is a similar color so I will use that I'm just going to decorate around here I'm just using the square brackets to rotate them so they don't all have the exact same orientation so this is called dug up so you're too light so these are the named horrendously let's look for the light one on okay first I'm out on the path as well like

[2:24:21] so there we go we have some some soil Oh dead skeleton yeah kind of some great ideas now guys keep them coming let's get some scallions down what kind of scallions do you one chicken quest has some nice ones let's let's through that is it always someone's just left this cut in the corner but they have done maybe there's like a bit in a big fight outside recently so it's just the floor here with their bodies imprisoned named child I can do that if that's what you want

[2:24:56] we've got like the same guy there we go get somebody sitting up against the wall these people don't like to clean up their their dead bodies they like to UM leave them out to scare any passerby it's free some blood out here as well sweet as you can see it's already coming together like that because they're buddies you a bit of flow decoration I want to add I won't add some grass but I

[2:25:29] don't want it to be bright grass because that's not really the stop again for you I think the lunar grass is quite it look perfect that's very um that you can see here zoom in it's very desaturated grass so it will fit this area quite nicely also let's get some on that down the identity map my grass quite close to the walls sort of give the fact that it's built up around all of that also near rivers as well as quite handy so you do stuff like that so it feels like it's just throw

[2:26:07] down a few patches just initially throw down some patches in just clumps of four two by twos grids like so there's some on the inside as well just gives the same one oh the trade might be completely gray by the end of it that's outside the door great place for it he

[2:26:40] made that the chrome dungeon inside the interiors of the corner under were done by mater Rhine and some trees ah yes trees well I've got up in trees yeah that's like basic basic mapping when I want let's get some dead ones luckily it's called dead tree one it's a great one any game he's out here

[2:27:17] throw down some grass as well no grass some broken twigs and stuff like that you see trees and even make things start to look a little bit nicer let's get a bit variation as well we have the smaller dead tree is that the darker one okay I tend to just pair trees together make little clumps of them say and another way let's just give it's nice

[2:27:49] some nice to put some other things next to larger things to get that form off quite nicely same with the old leafless bushes I might find a few of those as well [Music] yeah throw those down here as well if you spread one of those in the courtyard and already been clearing up after himself I'll take it unit did much weight in so

[2:28:23] that's threw down maybe a tree in here as well we see that Canyon it's full spit let's throw in some of this patch this Brown just thought if the air a bit more oh that doesn't look good at all we've done that over there as well didn't I I did you gotta be careful sometimes yeah you can create some strange strange blending Oh see

[2:28:55] turn off the overlay yeah I put a few things too close to each other to make that too much of a difference are you doing enough maybe I do want to do more of a difference let's maybe yep let's just put that back it's gonna not blend too well with the that's the well the lighter area - well it's just too careful about that gave the cooler looks a bit better now it's actually yeah do

[2:29:26] that in the face as well because these putts are obviously on packed earth yeah this just if that be quite cool that makes it look spin nice now let's get the floor all the floors in see as I said it comes together quite quickly just starting out the scenery so I look back up the chat what's everyone doing how's everyone doing should I say the world boom stuff so cool it really is I did this part my favorite part of I build an environment is just sort of the world building and sort of making it

[2:29:56] make logical sense it's good fun so yeah trying to think of things like furnaces also building to be here it would be where what they doing why is that a specific object in that corner stuff like that think about the fact while we're here let's add a few more scenery items to the floors I say people are just leaving crates around probably like front windows they since put create their single one next to it okay it's like hurry up some of

[2:30:29] these crates of barrels are a good way of filling areas quickly Thanks I assume that's why we have so many of them because everybody wants to have their own barrel you're in great let's also put these stairs in here as well so these ones you're gonna enter from here rotate them under Nikki yeah don't worry

[2:31:01] not quite this ones facing north at once facing west that one's faith in yeast so this one let's find out to take a hold out there can't retail what I'm doing there but essentially I'm just drawing down the UM the not the rounded edge but the inside rounded edge I don't know what you'd call that I tend to call them in corns but that's just my

[2:31:46] yeah behind it let's do a quick time check high-five we're on our last half an hour say we'll be tracking these things up soon I've got my come on stairs in I need this this room to be doing something still let's make some interests first maybe this could be like I know whoever sits in this chair I just realized that right after you finish this rug what

[2:32:17] we're doing they get the insides of this just quickly bring that together it's quite a nice rug these tables and chairs do something a bit out of place now yeah needs of armor stands you are so right in fact I had them right there didn't I you can see them I saw them earlier and I like to look at them oh let's tunnel at my consulate wadeoliver Leon it's green why is it

[2:32:47] green we're looking at these statues notice actually these somber sets yep very good come out where would I put these they're only have any windows in the edges and I suppose we could just solve line the walls really coming like say maybe to get the side of that one

[2:33:19] and then maybe some aji enter as well there we go maybe that's too many but it certainly add a bit of colour to the walls we can probably prefer down actually I don't really like the idea of paying candles and walls or torches FFT it's a skull torch they could use that stands out quite a bit it's I mean this is genuinely becoming dark warriors fortress now

[2:33:56] awesome it's gone more nicely cobwebs we're getting cobwebs now and then if we have great web model laying around I say that and I made some for these support groups maybe layers could work I say it a fairly good good cobwebs and they render up it's strange and I can't read penny into Commons hopefully

[2:34:27] haven't I paid a little bit bright this is cork isn't gorg but I mean if there's ever an extension to the womanís its place we could a place this up there she's ever ever ever asked for or over this book needed definitely could do that thank you trying to

[2:34:58] see how this looks it's definitely definitely come along now so let's do it that room degree up here let's get these assets I just put down here on the upper floor as well there's definitely they'll bring out again I don't want to put a torch on a wall with the window in it like that actually saying that that actually works these are very like windows yeah any other one day I know what else would have made sense I want to put them to the side either way just

[2:35:29] so it doesn't get too messy and it's have these on all of these corners over here as well but let's just have them on the corners like so that makes it a bit more makes a bit nicer that's good come to dark the floor later I need something to go in these corners maybe maybe that's where the food is so let's put some tables over there just some all round tables

[2:36:00] [Music] perfect yep fits a bit nicer and then I can even put some crates behind it gives a bit more of a lived-in look [Music] and the barrel a barrel after barrel go

[2:36:31] get those barrels in there see that gives it also from the outside as well she looking through the windows and she looks like the stuff in that and now just to quickly populate those tables with something it's just what were they gonna be in one here seems pretty pretty happy so let's give them some lobsters I mean pretty happy pretty rich yes you know rich people eat lobsters the song therefore may be not a lobster on every table that's not a table that's a staircase over there maybe mix up with some tuna the the

[2:37:05] other thing that rich people like to eat tuna and that's for a candle on the table as well because wanna set the mood [Music] second saying beer oh my god yeah obviously I mean this person's having a candle they're sharing the kind

[2:37:36] of actually these were sharing a beer and these guys are sharing a lobster unfortunately I can't really control it much further than that they can't move the objects quite as much if I'd made like unique tables with the assets on them mostly that would look a look a lot lot look make a lot more sense because they'd have like a table heat plate each with some food and maybe drink but I make do what we got now some enough dresses for some peers on table for them to share awesome back to the repository

[2:38:07] of good ideas come on chat you can do it add cakes of beer sort the same as oh yeah or barrels with a temp I thought I saw one of his earlier tonight was the cheesy barrel tap very clear thought as he a doctor or a so I didn't use them him to

[2:38:44] put needs by the food table probably would be gonna do oh my I'm lost I'm fine but I can mixed up by using take my over here so just gives there a slight angle so we have a have a place to get the food and a place to get the drink and we're looking quite decorated now we have 20 minutes to go which is should be enough to just sort of you know spend a few if you want minutes they're great in

[2:39:15] this area fix armorstand fix understand are did I miss one up did I I should just have you guys watched me do you work more often you can correct me for making mistakes Oh as I make mistakes even what are you designing I am working on just a nice little collaborative design stream we

[2:39:45] were just making a little environment taking saved thankee taking some comments from the chair and just off you know applying them having a nice relaxing time with my data essentially yet we started the stream with some straw polls to decide our direction the the decision was an artic wilderness the structure was a fort and then the characters are American hopefully that's come across

[2:40:15] here I did see someone say some banners and I didn't look for some banners but I didn't look very long so it's fine some different types of banners that is the banner we don't do John's banner I suppose I could just put some samurai flags down maybe no one's gonna be able to take them for that because these I believe are the castles ones but that you had corners I mean the very simple I

[2:40:47] think they're just the samurai cusamano on a red flag there's perfumer here as well oh yeah Sammy statue someone said that earlier I could put a specific zemerik statue down no there is one major enough that's the one that's what I'm thinking of it's a 2x1 IV to put that in between the

[2:41:18] three of course it's a 2x1 that's what that okay that's a bit bored not if it's like that usually let's find out why would that be give me a second I got a change to different maps where and I have no idea which one to some sort of saw searching for it aim lessly that might take too long

[2:41:49] actually they're good I mean we don't necessary need zemerik statues right we could just go with some nights I suppose a mile I could be too much like the UM but I should sleep on acid if Acala day wear that sleep one is did I even call it that I have sleep open still I've told him to go away didn't I

[2:42:20] that's a shame to give a clip of statues got a suggestion there say statues below ask the statues as entrances it gives nice practicality to it and then the

[2:42:51] statues which we're going to replace with these still most torches thing [Music] someone's come in the room I told them not to oh well I thought what they're asking me you showed me something you couldn't be see what it was oh I've mapped down how if I'm at bat down plate replace Bob with a fishing spot without realizing it well Bob must

[2:43:22] have escaped that's the lead double we're gonna yeah I'm gonna get rid of those and when replace it with statues and that's fine a good statue it's gonna be one by one and it's got a fit the style saying oh we don't have any radish evergreens but that wouldn't cool anti-sexual much yeah I mean yeah I suppose but the cat

[2:43:52] statue from one of them work that's a good show but I know that strike me we're looking for someone's asked for the brambles outside dog was its tower that is actually there's any statues here I know they have some goggles yeah ready for ya these assets are quite nice actually I remember I used I used these

[2:44:22] for the Easter chickens nest I took off the spikes right Oh quite nicely those are definitely evil looking assets as well so let's chuck them down so find the smaller versions actually because they might be taking too much of the put to town that's quite cool when he put the mic sideways on so sort of gives the guy tear this off pushers have grown

[2:44:52] around that's cool there as well other direction sweet that looks cool oh you're right I've not made any broken walls they would definitely add character so that's I'll show you what the wall c-prime have to do here I'm

[2:45:24] gonna take out a section at angle so it would be very good than fortification if it's got a hole in it yeah be fine if I don't do a complete one I just do like some damage so let's get the crumbles the crumble left that should do the job if a bit on the right

[2:45:55] I suppose that solver tells me exactly which way they wanted me to map it probably on the inside hold the tile not the outside okay good so you got like a little break in there officer doesn't match the floor above so let's apply that now let's just remove them too and them too let's create a diagonal piece here and there I've got that little bit obviously the floors I can pre thin here

[2:46:27] and I have an asset that I made for Dragon's Lair - in um Gao that should help me figure out where that is you wait there it is it's from these fall off assets there we go the third one so yeah as you can see there that's just a little bit I said that soul just pretends there's a bit of

[2:46:58] wood sticking out there and it just gives a a bit of depth to that fall off that's that yeah to the edge so now we got a bit of broken there we can throw in some rubble so do we have some rubble right now we got some roots I could probably throw those down there we go this rubble well I see that stone pile

[2:47:30] [Music] okay it's got a slightly broken wall and now could this be used as a shortcut I mean technically if we sort of rework these assets a bit more that could be used as a shortcut so good work obviously I probably angle it in that direction so it's be easier to get to but or if you just blow up the wall completely and just be able to run through it it might be easier yeah because this place is I mean I don't want to completely run down I didn't

[2:48:00] want to be a completely ruined fortress but yeah I'd want to build damage and make it seem like it has seen seen a few battles awesome I would like for time here last ten minutes let's have a look at what the chat saying could a future stream the e mapping fan-made maps it oh that would be cool family you know mapping out a fan-made map that'd be definitely give me some more direction to go in but it wouldn't be overly collaborative but if that's what you want to see you nobody can certainly look into do some like that wildlife you're right there should

[2:48:32] be some wildlife in there let's give us a spider just their standard spider for now don't accrete people that too much but I need eke spider called spider who thought let's throw a few this down in here maybe here as well maybe up this floor maybe that's what this building is is this room is just a spider room clearly that's what it was all along we didn't know what it was for and now we know it

[2:49:03] is for spiders that's fear throw a few more spiders in there France yeah we did some rats as well that's a good point rats now which need the one round eight me probably pulling in the furnace and oh I didn't really done much with the the barracks for a while have I maybe I should show you the barracks some love in the last few minutes by filling it

[2:49:34] full of rats yeah what you telling me oh he told me to stand up I don't have time 8mm father sort of bats I suppose I must look at the Oh bear yeah that's a good one have to put some of those outside and want to go out there then would we go through here yeah I was a soft opening I would

[2:50:08] be able to solve polish' for maps square in three hours but in retrospect maybe pushing a bit too far but we have like a nice we have a thought we have flop multiple floors we have rooms that have been somewhat decorated it has an evil feel ish I suppose definitely the dark feeling I might just throw down some more grass while we are still

[2:50:39] no doubt a bigger area here maybe that's my direction or ask of it where you are is it three they want I didn't click on it is let's grab four that's very dense grass oh you can't really see what I'm doing here but I'm just like building out grass here amongst the the bushes and I'm gonna Chuck down some just ambient bits here in there I would usually put a

[2:51:13] lot more thought into this but being a little quicker now I only have ten minutes left sweet so we get a nice place here I will check the check-in Oh a rowboat on a small pier that would be nice how quick can I make a small pier

[2:51:44] that's the row but that's the real question so a pier is pretty much the same concept of the bridge so I'm going to start on the floor of birth this I want it to be decking so I'm going to use an invisible overlay but I want to breathe over to this I'm gonna go with invisible brown because that oh this one might even because that is kind of decking the one that the rough of that big I need that

[2:52:16] only for scale with here find a nice piercer and brutal peer or some they look nice let's give them all the right way so as you can see here cuz they an angle this piece is a bit higher than that one because the floor below is something it should be so we're gonna make the full blow a little bit easier to use for me I can run over a little bit to be fair if I run over building this pier so be it

[2:52:46] I just realized that I mean I'm the only really person yeah they already have to slow down else down do I have anyone else to go back to work except just landing this land out so it's a bit more on the easy to focus hasn't caused too much for problem as well I just wanted to plan that but actually made it too

[2:53:23] small say again earlier much like I needed to make it reach the floor I'm trying to go over here and select that height over there apply it to the beginning of the of it no money to lever this one down a bit as well that's like grab that is that better oh that's blowing them both I don't

[2:53:55] wanna do that I've actually saying that this peer isn't so as you can see here they're not skewed so especially get appear that you're gonna ski for me so this has I'll just let me tell you whether it's skiing or not there's this one skewing I don't think the brutal peer that's all skew so let's find a different peer there's quite a few different peer sets to look for all and instantly click back on them ones some somebody a bit brighter but they do Hill skew so now you can see what I mean so

[2:54:26] when they ski I think I know one and they've got the hill ski you know the option turned on they actually try and you know abide by the train instead of just moving up and down without any sort of distortion as you can see here these aren't distorting at all well these ones are so it's not the best color I should prefer the brutal color but that is like a bit myself and now I can grow some posts to hold that up this might be too tall oh no that is

[2:54:59] literally the perfect size there's a good back to top down because it's hard to actually do things an ankle like that when you're working in multiple floors something like that actually these aren't actually square are they let's go with the Goblin once again onesies earlier earlier you know oh I think the right size they they might be too tall they are slightly too tall suppose I

[2:55:31] could nap from the outside that would solve that problem not perfect but then how we're gonna reach reach the pier in fact yeah I need to drop this down anyway daily see let's get back into your height mapping mode on the floor too and get back into 3d V and let's just throw this go down a little bit so I use my decrease tool seems like

[2:56:03] a good family to use apply that to the rest awesome yeah a bit close to the river now and so now if I can get to this floor throw down on a boat I said I said I take a break off I free this to get walking around I didn't and now my back suffering for it see I don't do like I do and listen when things start to stand up vote that's

[2:56:34] what a small boat that's quite cool that's waiking here we go here we got our Viking themes our family things even maybe some feminists visiting mmm they're literally caught Vikings aren't they that he gave yeah it got some Viking visitors I think that who they're fighting with I never treated who knows

[2:57:07] and let's get some crates can't have too many crates in the game it's the chat saying play the fighting spiders oh yeah the spiders are a problem in fact they're spiders they also need some boxes cuz every room in this box is maybe not quite so many

[2:57:43] I says no so quite so many and they had more and some barrels I felt there's too many spiders here cool that docker she adds quite a lot that's twice and I managed to build it in time as well I didn't think I'd do that it's rapid rapid dock building that is let's get back to the chat what we saying this is

[2:58:18] the room crafting guild no it would uh would make very good room crafting guilt there's not much for in crafting to be done here just spiders rats and zemerik innocent women just some fires down yeah could do like a little breakout area down here maybe get a little campfire going in maybe some guards are taking it easy

[2:58:49] but down here outside the barracks it makes big to close the barracks maybe the down here discussing about this earth damaged wall oh it's except account firing they're just fine [Music] yeah this is even less to get out or you can walk out of it let me just find some

[2:59:22] minus five okay it's got the logs it has got the logs perfect there we go currently see it there the floor is sort of hiding it to make that a bit brighter laude I'll fire there let's get it they all see like a log that's a big log that's

[2:59:55] quite a big one as well maybe they're up against the wall for that one yeah that's been like so and then a smaller one for the edge I can't unfortunate put people in those in their seats unfortunately to get someone sitting down you have to actually build the seat into their into their model and their config and I won't be doing that let's just take wait this airing a bit more with some scenery throw down some grass as we are about to

[3:00:30] call this call into this as we are with approach six but we still have time to put it down a few more crates and barrels okay meet little area there for the guards actually let's put some of those warriors down here so actually looks like a scene use sweet and then put those in there as well and actually at realize this some barracks is completely greatness become heaven that

[3:01:02] now that's great and that is great the barrel the barrel go awesome I think that is where I will call and into this so I don't want to just call it straight up where what's been it's been a few minutes just looking at what we've got gonna look at the chat roll my shoulders I'm gonna take a drink don't

[3:01:37] need to show walk around it ah I can't walk around it unfortunately I'd have to unpack and submit and do all that nice jazz and I'm not really seni of up I don't even named it something but I should have named it it's kind of just called temp underscore wild so I can get it in game you know tonight and yeah show everyone a picture of it tomorrow oh did I ever will so happens yes Spears

[3:02:08] that means let's actually look at this in its entirety so I'm going to drag this out over here can you see this window I was floating now so you're gonna be able to see it before that three but if you like yep you can't seek this flowing nice stream delay okay cool let's just make it really big then like actually saying when you make it more big when you make it bigger it just

[3:02:38] small big time to just throw two throws out the field of view it's not really that good but it's a little bit nice to look out for the stream say do you know so here's what we've built today and just a roughly three hours I'd say a bit less than three hours goods was he doing lots of talking and looking at the chant I say we have ourselves a four in this off wild Arctic region we have a mountain in the background would have been nice to add a bit more detail up there but you can always come back to that in the future if we ever feel the need to I was thinking like a small

[3:03:09] little fence as well a bit like the area around mountain camp for the mana door quest that'll be quite cool so good I mean fort here we have a bunch of evil characters outside yeah lots of blood lots of skeletons say obviously awards in for here at some point we have a thought and then we have our main buildings so we have barracks with their rats it creates upstairs that's a bit disappointing but we can move about now we got the furnace and what the Smith's

[3:03:42] room I suppose in fact let's put a Smith down one last thing I can't receive I think of my searches now this guy has Peyman yep perfect he looks just like the guy who'd be here although he's not quite got enough red on him then we have the barracks and then we have our mean banquet hall we got a gallery above that and then of course our spider room they're free nice

[3:04:12] for neither spider room so there we have it hopefully you've all enjoyed the design strip today I have this has been great fun something every night doing is just sort of showing to the players how how we sort of the environments are built and constructed and my thought process is as I go along although I think my thought processes are a bit a bit different when I've got a thousand people for Earth watching to be expected awesome I'm gonna stop if the ground so erratically now and just softly hit

[3:04:42] leave it leave it like that I think without the route and it looks nicer we've opposite the four buildings in but it's a nice to see what's inside the buildings awesome let's have a look at the chart we should do this every month huh that'd be nice I think it logistically might be a bit easier now that we are working from home that I could I should do this outside of my technical my main hours and maybe a bit easier to fit in and to be Firth I quite like and doing the sort of thing so they doing outside of my work hours

[3:05:13] isn't so bad but they might make it a bit easier for Americans to partake be quite so early for them oh yeah I never I should did for the statue so did I so easily distracted I go I've sort of completely destroyed my UI now I see trying to find some statues to put down might be difficult I could just put down the ones first in the list which were the one of you want PvP arena the other

[3:05:46] ones which tee not fit at all yeah that's Gary that guy I suppose this may be the great box that's not get those up I guess Levi that well we can't want to in the future but it's probably good if I sign often sign up before I start getting into it too much use the public a statue put chat into end I mean you know what okay let's do that

[3:06:19] is it easy or is it into sir no chat I mean that's not quite all I wanted but it's technically Janet maybe that's what so let's find another one [Music]

[3:06:50] now I've been told to try Lord magnet that if the no I think that was the name was a model not the name of the config oh there we go you've got big boy there biggest boy boss probably good place to start right let's put him outside the front there we go knock knock who's there

[3:07:21] it's dad very Cape that they were Indian all court would look perfect they're uh the court would look quite nice but I feel like the red of jihad does actually and it brings out the highlights everyone's if I did just shows I didn't put nearly our flags on this building see he fit there yeah just as you come across you just get rain to fund thanks model any eye that has got me the there's a strike slight delay beer we've

[3:07:53] got the got the Lord magma the name behind the reason behind the name Lord magma is I think that was the model name of the of Chad Lord Magnus I thought it sounds like a working title of it was just what the young the artist had decided that that's what this guy was he was the Lord of Magnus but no one ever knew awesome thank you all for joining me I would actually figure out who's on this again this transition back it's you here so it's just my face and that looks

[3:08:24] fantastic so thank you for joining me that was the first attempt at my the design story from my room looks like it's gone quite well hopefully uh everybody some more of these in the future and yeah stay safe everyone and yeah thank you thank you all for joining me here and that is at the end so yeah thank you [Music]
