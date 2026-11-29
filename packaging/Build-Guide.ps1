$ErrorActionPreference='Stop'
$root=Split-Path -Parent $PSScriptRoot
$docs=Join-Path $root 'docs';$templates=Join-Path $docs 'guide-src'
$zh=[IO.File]::ReadAllText((Join-Path $templates 'zh-Hans.html'))
$en=[IO.File]::ReadAllText((Join-Path $templates 'en.html'))
function Body([string]$html,[string]$prefix){
 $content=[regex]::Match($html,'(?is)<main[^>]*>(.*)</main>').Groups[1].Value
 if(!$content){throw 'Guide template is missing its main content. / 安装说明模板缺少主要内容。'}
 $content=[regex]::Replace($content,'id="([^"]+)"',('id="'+$prefix+'-$1"'))
 return [regex]::Replace($content,'href="#([^"]+)"',('href="#'+$prefix+'-$1"'))
}
$style=[regex]::Match($zh,'(?is)<style>(.*)</style>').Groups[1].Value
$extra=@'
[hidden]{display:none!important}.language-bar{position:sticky;top:0;z-index:10;display:flex;align-items:center;justify-content:space-between;gap:16px;padding:14px 0 18px;margin-bottom:18px;border-bottom:1px solid #dce5f0;background:#fff}.language-bar strong{font-size:16px}.language-options{display:flex;gap:8px}.language-options button{border:1px solid #b6cdeb;border-radius:8px;padding:8px 18px;font:inherit;line-height:1.4;background:#f5f9ff;color:#0756ba;cursor:pointer}.language-options button[aria-pressed=true]{background:#0756ba;border-color:#0756ba;color:#fff}.download-box{display:flex;flex-wrap:wrap;align-items:center;gap:12px;padding:18px 20px;border:1px solid #c7dcf5;border-radius:10px;background:#f2f7ff;margin:20px 0}.download-box a.primary{background:#0756ba;color:white;text-decoration:none;padding:10px 18px;border-radius:8px;font-weight:600}article[lang=en]{font-family:"Segoe UI",Arial,sans-serif;line-height:1.8}article[lang=en] nav{display:block}article[lang=en] section{margin-top:28px}@media(max-width:600px){.language-bar{align-items:flex-start;flex-direction:column}.language-options{width:100%}.language-options button{flex:1}.download-box{align-items:stretch;flex-direction:column}}@media print{.language-bar{display:none}article[hidden]{display:none!important}}
'@
$script=@'
(()=>{const allowed=['zh-Hans','en'];const params=new URLSearchParams(location.search);let language=params.get('lang');if(!allowed.includes(language)){try{language=localStorage.getItem('roblox-space-guide-language')}catch(e){}}if(!allowed.includes(language))language=document.documentElement.dataset.defaultLanguage;function select(value,persist){document.documentElement.lang=value;document.querySelectorAll('[data-guide-language]').forEach(article=>article.hidden=article.dataset.guideLanguage!==value);document.querySelectorAll('[data-language-choice]').forEach(button=>button.setAttribute('aria-pressed',String(button.dataset.languageChoice===value)));document.title=value==='en'?'Roblox Space - Installation Guide':'Roblox 空间 · 安装必看';if(persist){try{localStorage.setItem('roblox-space-guide-language',value)}catch(e){}window.scrollTo({top:0,behavior:'auto'})}}document.querySelectorAll('[data-language-choice]').forEach(button=>button.addEventListener('click',()=>select(button.dataset.languageChoice,true)));select(language,false)})();
'@
$zhBody=Body $zh 'zh';$enBody=Body $en 'en'
foreach($entry in ,@('Installation-Guide.html','en')){
 $language=$entry[1];$zhHidden=if($language -eq 'en'){' hidden'}else{''};$enHidden=if($language -eq 'zh-Hans'){' hidden'}else{''}
 $html='<!doctype html><html lang="'+$language+'" data-default-language="'+$language+'"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1"><title>Roblox Space · Installation Guide / 安装必看</title><style>'+$style+$extra+'</style></head><body><main><div class="language-bar"><strong>Roblox Space</strong><div class="language-options" role="group" aria-label="Language / 语言"><button type="button" data-language-choice="zh-Hans" aria-pressed="'+($language -eq 'zh-Hans').ToString().ToLowerInvariant()+'">华语</button><button type="button" data-language-choice="en" aria-pressed="'+($language -eq 'en').ToString().ToLowerInvariant()+'">English</button></div></div><article lang="zh-Hans" data-guide-language="zh-Hans"'+$zhHidden+'>'+$zhBody+'</article><article lang="en" data-guide-language="en"'+$enHidden+'>'+$enBody+'</article><noscript><p>语言切换需要启用浏览器 JavaScript。Language switching requires JavaScript.</p></noscript></main><script>'+$script+'</script></body></html>'
 [IO.File]::WriteAllText((Join-Path $docs $entry[0]),$html,[Text.UTF8Encoding]::new($true))
}
Write-Output 'Built self-contained Chinese / English installation guides. / 已生成可离线阅读的华语和英文安装说明。'
