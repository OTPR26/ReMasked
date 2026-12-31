// Group rows keep the section list visible while the right pane owns focus.
- (void)revealEntry {
    [self.view layoutIfNeeded];
    if (_groupActive && _dropdown>=0 && _choicePopup) {
        UIView* option=[_choicePopup viewWithTag:20000+_dropdown];
        if (option) [_choicePopup scrollRectToVisible:[option convertRect:option.bounds toView:_choicePopup] animated:NO];
        return;
    }
    UIView* entry=[self.detailStack viewWithTag:10000+_groupRow];
    if(entry) [self.detailScroll scrollRectToVisible:[entry convertRect:entry.bounds toView:self.detailScroll] animated:NO];
}

- (void)finishEntry:(Menu::WriteResult)result {
    _model->Refresh();
    [self refreshAppearance];
    if (_groupActive) [self revealEntry];
    if (result.Error) [self showError:Text(result.Message)];
}

- (void)activateEntry:(int)i choice:(int)choice {
    if (i<0 || i>=int(_entries.size())) return;
    auto row=_entries[i];
    if(!row.Enabled) return;
    _groupRow=i;
    _groupActive=true;
    if(row.Kind==Menu::RowKind::Choice && choice<0) {
        _dropdown=row.Value;
        [self refreshAppearance];
        [self revealEntry];
        return;
    }
    _dropdown=-1;
    if(row.Kind==Menu::RowKind::Action && row.Activate) [self finishEntry:row.Activate()];
    else if(row.Kind==Menu::RowKind::Toggle && row.Write) [self finishEntry:row.Write(!row.Value)];
    else if(row.Kind==Menu::RowKind::Choice && row.Write && (!row.ChoiceAvailable || row.ChoiceAvailable(choice)))
        [self finishEntry:row.Write(choice)];
}

- (BOOL)handleSectionInput:(const Menu::Input&)input time:(double)now confirm:(bool)confirm back:(bool)back right:(bool)right {
    const auto* group=_model->FocusedRow();
    if(!group || (group->Children.empty() && !group->Report)) return NO;
    int direction=input.Up?-1:input.Down?1:input.Left?-2:input.Right?2:0;
    bool move=direction && (direction!=_heldDirection || now>=_nextMove);
    if(move) _nextMove=now+(direction==_heldDirection?0.10:0.32);
    _heldDirection=direction;
    if(!_groupActive) {
        if(!confirm && !right) return NO;
        _groupRow=0;
        while(_groupRow<int(_entries.size()) && !_entries[_groupRow].Focusable() && _groupRow<_reportStart) ++_groupRow;
        if(_groupRow==int(_entries.size())) return YES;
        _groupActive=true;
        _dropdown=-1;
    } else if(back) {
        _suppressBack=true;
        [self handleBackAction];
        return YES;
    } else if(_groupRow>=int(_entries.size())) return YES;
    else {
        auto row=_entries[_groupRow];
        if(_dropdown>=0) {
            if(confirm) { [self activateEntry:_groupRow choice:_dropdown]; return YES; }
            if(move && abs(direction)==1) _dropdown=std::clamp(_dropdown+direction,0,int(row.Choices.size())-1);
            else if(move && direction==-2) _dropdown=-1;
            else return YES;
        } else if(move && abs(direction)==1) {
            for(int i=_groupRow+direction;i>=0 && i<int(_entries.size());i+=direction) {
                if(_entries[i].Focusable() || i>=_reportStart) { _groupRow=i; break; }
            }
        } else if(move && abs(direction)==2 && row.Kind==Menu::RowKind::Number && row.Enabled && row.Write) {
            [self finishEntry:row.Write(std::clamp(row.Value+(direction/2)*row.Step,row.Minimum,row.Maximum))];
            return YES;
        } else if(move && direction==-2) _groupActive=false;
        else if(confirm || right) { [self activateEntry:_groupRow choice:-1]; return YES; }
        else return YES;
    }
    [self refreshAppearance];
    if(_groupActive) [self revealEntry];
    return YES;
}

- (UILabel*)sectionLabel:(NSString*)text strong:(BOOL)strong {
    UILabel* label=[UILabel new];
    label.text=text; label.numberOfLines=0;
    label.font=Font(strong?15:13.5,strong);
    label.textColor=strong?TextPrimary():TextSoft();
    return label;
}

- (void)drawSection:(const Menu::Row&)group {
    self.detailHelp.text=group.DynamicText?Text(group.DynamicText()):Text(group.Help);
    _entries.clear();
    auto lines=group.Report?group.Report():std::vector<Menu::ReportLine>{};
    if(group.ReportMeter && !lines.empty() && lines.front().label==group.Key) {
        auto [have,total]=group.ReportMeter();
        [self.detailStack addArrangedSubview:[self sectionLabel:Text(lines.front().value) strong:YES]];
        UIProgressView* meter=[[UIProgressView alloc] initWithProgressViewStyle:UIProgressViewStyleDefault];
        meter.progressTintColor=AccentBright(); meter.trackTintColor=ControlWell();
        meter.progress=total?float(have)/total:0;
        [self.detailStack addArrangedSubview:meter];
        lines.erase(lines.begin());
    }
    for(auto row:group.Children) {
        if(row.Shown && !row.Shown()) continue;
        if(row.Available) row.Enabled=row.Available();
        if(row.UpperLimit) row.Maximum=row.UpperLimit();
        if(row.Read) row.Value=row.Read();
        _entries.push_back(std::move(row));
    }
    size_t childCount=_entries.size();
    _reportStart=int(childCount);
    for(const auto& line:lines) {
        Menu::Row item; item.Key=line.label; item.Text=line.value; item.Kind=Menu::RowKind::Info;
        _entries.push_back(std::move(item));
    }
    __weak ReMaskedSettingsPanel* weakSelf=self;
    CGFloat scale=MenuScale(), height=(TARGET_OS_TV?66:44)*scale;
    for(int i=0;i<int(_entries.size());++i) {
        auto& row=_entries[i];
        bool report=i>=int(childCount);
        bool focused=_groupActive && _groupRow==i;
        if(report || row.Kind==Menu::RowKind::Heading || row.Kind==Menu::RowKind::Info) {
            UIStackView* card=[UIStackView new];
            card.axis=UILayoutConstraintAxisHorizontal; card.spacing=8*scale; card.alignment=UIStackViewAlignmentCenter;
            if(report) {
                const auto& line=lines[i-childCount];
                UIImage* art=[self trackerTile:line.tile];
                if(art) {
                    UIImageView* image=[[UIImageView alloc] initWithImage:art];
                    image.contentMode=UIViewContentModeScaleAspectFit;
                    image.alpha=line.value=="MISSING"?0.5:1;
                    CGFloat side=(TARGET_OS_TV?34:22)*scale;
                    [image.widthAnchor constraintEqualToConstant:side].active=YES;
                    [image.heightAnchor constraintEqualToConstant:side].active=YES;
                    [card addArrangedSubview:image];
                }
                card.backgroundColor=focused?BarFocused():BarIdle();
                card.layoutMarginsRelativeArrangement=YES;
                card.layoutMargins=UIEdgeInsetsMake(6,10,6,10);
                card.layer.cornerRadius=8;
                [card.heightAnchor constraintGreaterThanOrEqualToConstant:height].active=YES;
            }
            [card addArrangedSubview:[self sectionLabel:Text(row.Key) strong:row.Kind==Menu::RowKind::Heading]];
            if(!row.Text.empty()) {
                UILabel* value=[self sectionLabel:Text(row.Text) strong:NO];
                value.textAlignment=NSTextAlignmentRight;
                [value setContentHuggingPriority:UILayoutPriorityRequired forAxis:UILayoutConstraintAxisHorizontal];
                [card addArrangedSubview:value];
            }
            card.tag=10000+i;
            [self.detailStack addArrangedSubview:card];
            continue;
        }
        UIStackView* wrapper=[UIStackView new]; wrapper.axis=UILayoutConstraintAxisVertical;
        wrapper.tag=10000+i;
        NSString* trailing=row.Kind==Menu::RowKind::Toggle?@"":row.Kind==Menu::RowKind::Choice?[Text(row.ValueText()) stringByAppendingString:@"  ▾"]:Text(row.ValueText());
        UIButton* entry=[self makeActionCard:Text(row.Key) trailing:trailing enabled:row.Enabled accent:focused height:height action:^{ [weakSelf activateEntry:i choice:-1]; }];
        [wrapper addArrangedSubview:entry];
        if(row.Kind==Menu::RowKind::Toggle) {
            ReMaskedTogglePill* pill=[ReMaskedTogglePill new]; pill.on=row.Value!=0; pill.enabled=row.Enabled;
            pill.userInteractionEnabled=NO; pill.translatesAutoresizingMaskIntoConstraints=NO;
            [entry addSubview:pill];
            [NSLayoutConstraint activateConstraints:@[
                [pill.trailingAnchor constraintEqualToAnchor:entry.trailingAnchor constant:-10],
                [pill.centerYAnchor constraintEqualToAnchor:entry.centerYAnchor],
                [pill.widthAnchor constraintEqualToConstant:(TARGET_OS_TV?120:76)*scale],
                [pill.heightAnchor constraintEqualToConstant:height*0.62]]];
            for(UIView* sub in entry.subviews) if([sub isKindOfClass:UILabel.class] && ((UILabel*)sub).textAlignment!=NSTextAlignmentRight)
                [sub.trailingAnchor constraintLessThanOrEqualToAnchor:pill.leadingAnchor constant:-6].active=YES;
        } else if(row.Kind==Menu::RowKind::Number) {
            ReMaskedSliderBar* slider=[ReMaskedSliderBar new]; slider.minimumValue=row.Minimum; slider.maximumValue=row.Maximum;
            slider.value=row.Value; slider.step=row.Step; slider.enabled=row.Enabled; slider.editing=focused;
            auto write=row.Write; auto format=row.Format;
            slider.onValueChanged=^(int v) {
                if(!write) return;
                auto result=write(v);
                if(result.Error) { [weakSelf finishEntry:result]; return; }
                for(UIView* sub in entry.subviews) if([sub isKindOfClass:UILabel.class] && ((UILabel*)sub).textAlignment==NSTextAlignmentRight)
                    ((UILabel*)sub).text=Text(format?format(v):std::to_string(v));
            };
#if !TARGET_OS_TV
            [slider addAction:[UIAction actionWithHandler:^(__kindof UIAction*){[weakSelf refreshSettings];}]
                forControlEvents:UIControlEventTouchUpInside|UIControlEventTouchUpOutside|UIControlEventTouchCancel];
#endif
            [slider.heightAnchor constraintEqualToConstant:height*0.6].active=YES;
            [wrapper addArrangedSubview:slider];
        }
        [self.detailStack addArrangedSubview:wrapper];
    }
    if(_groupActive && _dropdown>=0 && _groupRow<int(_entries.size())) {
        [self showSectionDropdown:_entries[_groupRow] height:height];
    }
}

- (void)showSectionDropdown:(const Menu::Row&)row height:(CGFloat)height {
    [self.view layoutIfNeeded];
    UIView* anchor=[self.detailStack viewWithTag:10000+_groupRow];
    if(!anchor || row.Choices.empty()) return;
    [self.detailScroll scrollRectToVisible:[anchor convertRect:anchor.bounds toView:self.detailScroll] animated:NO];
    UIControl* backdrop=[[UIControl alloc] initWithFrame:self.view.bounds];
    backdrop.autoresizingMask=UIViewAutoresizingFlexibleWidth|UIViewAutoresizingFlexibleHeight;
    [self.view addSubview:backdrop];
    _dropdownBackdrop=backdrop;
    __weak ReMaskedSettingsPanel* weakSelf=self;
#if !TARGET_OS_TV
    [backdrop addAction:[UIAction actionWithHandler:^(__kindof UIAction*){[weakSelf handleBackAction];}]
        forControlEvents:UIControlEventTouchUpInside];
#endif
    CGRect frame=[anchor convertRect:anchor.bounds toView:backdrop];
    CGRect pane=[self.rightPane convertRect:self.rightPane.bounds toView:backdrop];
    CGFloat top=CGRectGetMaxY(frame), above=CGRectGetMinY(frame)-CGRectGetMinY(pane), below=CGRectGetMaxY(pane)-top;
    CGFloat inset=8*MenuScale(), itemHeight=height*0.88, gap=3*MenuScale();
    CGFloat content=inset*2+(itemHeight+gap)*row.Choices.size()-gap;
    BOOL placeAbove=below<content && above>below;
    CGFloat available=placeAbove?above:below;
    CGFloat popupHeight=MIN(content,MAX(itemHeight,available));
    _choicePopup=[[UIScrollView alloc] initWithFrame:CGRectMake(frame.origin.x,placeAbove?CGRectGetMinY(frame)-popupHeight:top,frame.size.width,popupHeight)];
    _choicePopup.backgroundColor=ControlWell();
    _choicePopup.layer.cornerRadius=12; _choicePopup.layer.borderWidth=2;
    _choicePopup.layer.borderColor=IdleBorder().CGColor;
    [backdrop addSubview:_choicePopup];
    int index=_groupRow;
    for(int n=0;n<int(row.Choices.size());++n) {
        UIButton* option=[self makeActionCard:Text(row.Choices[n]) trailing:n==row.Value?@"✓":@"" enabled:!row.ChoiceAvailable || row.ChoiceAvailable(n) accent:n==_dropdown height:itemHeight action:^{[weakSelf activateEntry:index choice:n];}];
        option.tag=20000+n;
        option.frame=CGRectMake(inset,inset+(itemHeight+gap)*n,MAX(1,frame.size.width-2*inset),itemHeight);
        if(n!=row.Value && n!=_dropdown) { option.backgroundColor=UIColor.clearColor; option.layer.borderWidth=0; }
        [_choicePopup addSubview:option];
    }
    _choicePopup.contentSize=CGSizeMake(frame.size.width,content);
    [self revealEntry];
}
